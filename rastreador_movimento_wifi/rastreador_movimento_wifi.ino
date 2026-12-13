/*********************************************************************************
 * Projeto: Rastreador de Movimento Wi-Fi v1.1 - Detecção por CSI
 * Autor:   Carlos Henrique Tourinho Santana
 * GitHub:  https://github.com/henriquetourinho/rastreador-movimento-wifi
 * Versão:  1.1
 *
 * Descrição:
 * Detecta movimento de pessoas usando apenas as ondas do Wi-Fi do roteador
 * e um ESP32. Sem câmera, sem sensor PIR, sem nada visível no ambiente.
 *
 * ENTREGA:
 * - Leitura de CSI (Channel State Information) em ~51 subportadoras
 * - Tráfego constante via ping no gateway (~100 pacotes/s)
 * - Calibração automática com o ambiente vazio
 * - Notificações e comandos via bot do Telegram
 * - Registro persistente de eventos (LittleFS) com horário NTP
 * - Painel web com gráfico ao vivo, configurações e registro
 * - LED indicador + saída para o Serial Plotter
 *********************************************************************************/

/*
 * Como funciona:
 *  1. O ESP32 conecta no seu roteador e faz ping no gateway ~100x/s,
 *     garantindo um fluxo constante de pacotes vindos do roteador.
 *  2. Para cada pacote recebido do roteador, lemos o CSI: amplitude do
 *     sinal em ~51 subportadoras OFDM.
 *  3. Com o ambiente parado, essas amplitudes ficam estáveis. Uma pessoa se
 *     movendo muda os caminhos de reflexão -> as amplitudes oscilam.
 *  4. Métrica = desvio padrão médio das amplitudes numa janela deslizante.
 *  5. Calibração automática com o cômodo vazio define o limiar.
 *
 * Placas: ESP32, ESP32-S2, ESP32-S3, ESP32-C3 (core Arduino-ESP32 2.x ou 3.x).
 * Bibliotecas: UniversalTelegramBot + ArduinoJson (Gerenciador de Bibliotecas).
 * Antes de gravar: copie config_example.h para config.h e preencha.
 */

// =================================================================================
// --- BIBLIOTECAS ---
// =================================================================================
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <time.h>
#include <stdarg.h>
#include <UniversalTelegramBot.h>
#include "esp_wifi.h"
#include "ping/ping_sock.h"
#include "config.h"
#include "tipos.h"

// =================================================================================
// --- PARÂMETROS DE DETECÇÃO ---
// =================================================================================
const int   LED_PIN        = 2;     // LED onboard (maioria das DevKits)
const int   PING_INTERVAL  = 10;    // ms entre pings -> ~100 pacotes/s
const int   WIN            = 50;    // janela deslizante (~0,5 s)
const int   CALIB_SECS     = 15;    // calibração com o cômodo VAZIO
const int   HOLD_MS        = 2000;  // mantém "movimento" por X ms após o último pico
const int   PRINT_EVERY    = 5;     // imprime 1 a cada N pacotes (~20 Hz)

const char* HOSTNAME       = "rastreador";       // http://rastreador.local
const char* LOG_FILE       = "/registro.log";
const char* LOG_OLD        = "/registro.old";
const size_t LOG_MAX       = 32 * 1024;          // rotaciona aos 32 KB

// =================================================================================
// --- CONFIGURAÇÃO EM TEMPO DE EXECUÇÃO (salva na NVS, editável no painel) ---
// =================================================================================
static Config cfg;
static SemaphoreHandle_t cfgMutex, logMutex;

static Config cfgGet() {
  xSemaphoreTake(cfgMutex, portMAX_DELAY);
  Config c = cfg;
  xSemaphoreGive(cfgMutex);
  return c;
}

static void cfgLoad() {
  Preferences p;
  p.begin("rastreador", true);
  cfg.tgToken  = p.getString("tg_token", TELEGRAM_TOKEN);
  cfg.tgChat   = p.getString("tg_chat",  TELEGRAM_CHAT_ID);
  cfg.local    = p.getString("local",    NOME_LOCAL);
  cfg.notify   = p.getBool  ("notify",   true);
  cfg.cooldown = p.getUInt  ("cooldown", 60);
  cfg.sens     = p.getFloat ("sens",     4.0f);
  p.end();
}

static void cfgSave(const Config& c) {
  xSemaphoreTake(cfgMutex, portMAX_DELAY);
  cfg = c;
  xSemaphoreGive(cfgMutex);
  Preferences p;
  p.begin("rastreador", false);
  p.putString("tg_token", c.tgToken);
  p.putString("tg_chat",  c.tgChat);
  p.putString("local",    c.local);
  p.putBool  ("notify",   c.notify);
  p.putUInt  ("cooldown", c.cooldown);
  p.putFloat ("sens",     c.sens);
  p.end();
}

// =================================================================================
// --- ESTADO GLOBAL ---
// =================================================================================
// Layout do buffer LLTF (64 subportadoras, pares imag/real int8):
// índices 0..31 = subportadoras 0..31, índices 32..63 = -32..-1.
// Ignoramos DC (0), guardas (27..37) e as 2 primeiras (podem vir inválidas).
static int subIdx[64];
static int nSub = 0;

static QueueHandle_t csiQueue, tgQueue;
static uint8_t apMac[6];

static float amp[WIN][64];
static float sumA[64], sumSq[64];
static int   winPos = 0, winCount = 0;

static volatile float metricEma = 0, threshold = 1e9;
static volatile bool  calibrating = true, motion = false;
static volatile int   lastRssi = 0;
static uint32_t calibStart = 0, calN = 0;
static double   calSum = 0, calSumSq = 0;
static float    calMean = 0, calStd = 0;
static uint32_t lastMotionMs = 0, motionStartMs = 0, lastNotifyMs = 0;
static float    motionPeak = 0;
static uint32_t frameCounter = 0;
static volatile uint32_t eventsToday = 0, eventsTotal = 0;
static int      eventsDay = -1;

// Pedidos vindos do Telegram/painel, executados no loop()
static volatile bool reqCalibrate = false, reqApplySens = false, tgReconfig = false;

static bool fsOk = false;
static WebServer server(80);

// =================================================================================
// --- UTILITÁRIOS: HORÁRIO, UPTIME, REGISTRO ---
// =================================================================================
static bool timeSynced() { return time(nullptr) > 1700000000; }

static String timestamp() {
  if (!timeSynced()) return "+" + String(millis() / 1000) + "s";
  time_t t = time(nullptr);
  struct tm tm;
  localtime_r(&t, &tm);
  char b[24];
  strftime(b, sizeof b, "%d/%m/%Y %H:%M:%S", &tm);
  return b;
}

static String uptimeStr() {
  uint32_t s = millis() / 1000;
  char b[32];
  snprintf(b, sizeof b, "%ud %02uh %02um", s / 86400, (s / 3600) % 24, (s / 60) % 60);
  return b;
}

static void countEvent() {
  eventsTotal++;
  if (timeSynced()) {
    time_t t = time(nullptr);
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_yday != eventsDay) { eventsDay = tm.tm_yday; eventsToday = 0; }
  }
  eventsToday++;
}

// Grava uma linha no registro persistente (e na serial)
static void logEvent(const char* fmt, ...) {
  char msg[200];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  String line = timestamp() + " | " + msg;
  Serial.printf("# %s\n", line.c_str());
  if (!fsOk) return;

  xSemaphoreTake(logMutex, portMAX_DELAY);
  File f = LittleFS.open(LOG_FILE, "a");
  if (f && f.size() > LOG_MAX) {
    f.close();
    LittleFS.remove(LOG_OLD);
    LittleFS.rename(LOG_FILE, LOG_OLD);
    f = LittleFS.open(LOG_FILE, "a");
  }
  if (f) { f.println(line); f.close(); }
  xSemaphoreGive(logMutex);
}

// Últimos `maxBytes` do registro, começando numa linha inteira
static String logTail(size_t maxBytes) {
  if (!fsOk) return "(armazenamento indisponível)";
  xSemaphoreTake(logMutex, portMAX_DELAY);
  String s;
  File f = LittleFS.open(LOG_FILE, "r");
  if (f) {
    size_t sz = f.size();
    if (sz > maxBytes) { f.seek(sz - maxBytes); f.readStringUntil('\n'); }
    s = f.readString();
    f.close();
  }
  xSemaphoreGive(logMutex);
  return s.length() ? s : String("(registro vazio)");
}

static void logClear() {
  if (!fsOk) return;
  xSemaphoreTake(logMutex, portMAX_DELAY);
  LittleFS.remove(LOG_FILE);
  LittleFS.remove(LOG_OLD);
  xSemaphoreGive(logMutex);
}

// =================================================================================
// --- TELEGRAM ---
// =================================================================================
// Enfileira uma mensagem; quem envia é a task do Telegram (não trava a detecção).
static void tgSend(const String& text, bool force = false) {
  Config c = cfgGet();
  if (!force && !c.notify) return;
  if (c.tgToken.length() < 20 || c.tgChat.length() == 0) return;
  OutMsg m;
  strlcpy(m.text, text.c_str(), sizeof m.text);
  xQueueSend(tgQueue, &m, 0);
}

static String statusText() {
  Config c = cfgGet();
  String s = "📡 Rastreador de Movimento Wi-Fi\n\n";
  s += "📍 Local: " + c.local + "\n";
  s += String("🚦 Estado: ") + (calibrating ? "CALIBRANDO" : (motion ? "🚶 MOVIMENTO" : "✅ parado")) + "\n";
  s += "📊 Métrica: " + String(metricEma, 4) + " / limiar " + (calibrating ? String("-") : String(threshold, 4)) + "\n";
  s += "🎚️ Sensibilidade (K): " + String(c.sens, 1) + "\n";
  s += String("🔔 Notificações: ") + (c.notify ? "ativas" : "silenciadas") + " (intervalo " + c.cooldown + " s)\n";
  s += "🔢 Eventos hoje: " + String(eventsToday) + " | total: " + String(eventsTotal) + "\n";
  s += "📶 RSSI: " + String(WiFi.RSSI()) + " dBm | IP: " + WiFi.localIP().toString() + "\n";
  s += "⏰ Online há: " + uptimeStr() + "\n";
  s += "🕐 " + timestamp();
  return s;
}

static const char* HELP_TEXT =
  "📡 Comandos do Rastreador\n\n"
  "/status - estado atual\n"
  "/registro - últimos eventos\n"
  "/calibrar - recalibrar (saia do cômodo!)\n"
  "/silenciar - pausar alertas\n"
  "/ativar - retomar alertas\n"
  "/sensibilidade N - K do limiar (1 a 15, menor = mais sensível)\n"
  "/intervalo N - segundos mínimos entre alertas\n"
  "/ping - testar conexão";

static void handleCommand(UniversalTelegramBot* bot, telegramMessage& m) {
  Config c = cfgGet();
  if (m.chat_id != c.tgChat) {
    bot->sendMessage(m.chat_id, "⛔ Acesso negado.", "");
    logEvent("Comando recusado do chat %s (%s)", m.chat_id.c_str(), m.from_name.c_str());
    return;
  }

  String t = m.text; t.trim();
  int sp = t.indexOf(' ');
  String cmd = sp < 0 ? t : t.substring(0, sp);
  String arg = sp < 0 ? "" : t.substring(sp + 1);
  int at = cmd.indexOf('@');
  if (at > 0) cmd = cmd.substring(0, at);
  cmd.toLowerCase();
  arg.trim();

  if (cmd == "/start" || cmd == "/ajuda" || cmd == "/help") {
    bot->sendMessage(m.chat_id, HELP_TEXT, "");
  } else if (cmd == "/status") {
    bot->sendMessage(m.chat_id, statusText(), "");
  } else if (cmd == "/registro" || cmd == "/log") {
    bot->sendMessage(m.chat_id, "📜 Registro recente:\n\n" + logTail(1500), "");
  } else if (cmd == "/calibrar") {
    reqCalibrate = true;
    bot->sendMessage(m.chat_id, "🧭 Calibrando por " + String(CALIB_SECS) + " s. Saia do cômodo / fique parado!", "");
  } else if (cmd == "/silenciar") {
    c.notify = false; cfgSave(c);
    logEvent("Notificações silenciadas via Telegram");
    bot->sendMessage(m.chat_id, "🔕 Alertas silenciados. O registro continua funcionando. /ativar para retomar.", "");
  } else if (cmd == "/ativar") {
    c.notify = true; cfgSave(c);
    logEvent("Notificações ativadas via Telegram");
    bot->sendMessage(m.chat_id, "🔔 Alertas ativados.", "");
  } else if (cmd == "/sensibilidade") {
    float k = arg.toFloat();
    if (k < 1 || k > 15) {
      bot->sendMessage(m.chat_id, "Uso: /sensibilidade 4  (1 a 15, menor = mais sensível). Atual: " + String(c.sens, 1), "");
    } else {
      c.sens = k; cfgSave(c); reqApplySens = true;
      logEvent("Sensibilidade alterada para K=%.1f via Telegram", k);
      bot->sendMessage(m.chat_id, "🎚️ Sensibilidade K=" + String(k, 1), "");
    }
  } else if (cmd == "/intervalo") {
    long s = arg.toInt();
    if (s < 0 || s > 86400 || arg.length() == 0) {
      bot->sendMessage(m.chat_id, "Uso: /intervalo 60  (segundos). Atual: " + String(c.cooldown), "");
    } else {
      c.cooldown = s; cfgSave(c);
      bot->sendMessage(m.chat_id, "⏱️ Intervalo mínimo entre alertas: " + String(s) + " s", "");
    }
  } else if (cmd == "/ping") {
    bot->sendMessage(m.chat_id, "🏓 pong! RSSI " + String(WiFi.RSSI()) + " dBm", "");
  } else {
    bot->sendMessage(m.chat_id, "Comando desconhecido. /ajuda", "");
  }
}

// Task separada: TLS com o Telegram leva ~1 s por chamada e não pode travar o CSI.
static void telegramTask(void*) {
  WiFiClientSecure client;
  client.setCACert(TELEGRAM_CERTIFICATE_ROOT);
  UniversalTelegramBot* bot = nullptr;
  uint32_t lastPoll = 0;

  for (;;) {
    if (tgReconfig || !bot) {
      tgReconfig = false;
      delete bot;
      bot = nullptr;
      Config c = cfgGet();
      if (c.tgToken.length() >= 20) bot = new UniversalTelegramBot(c.tgToken, client);
    }
    if (!bot || WiFi.status() != WL_CONNECTED) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }

    OutMsg m;
    while (xQueueReceive(tgQueue, &m, 0) == pdTRUE) {
      if (!bot->sendMessage(cfgGet().tgChat, m.text, "")) Serial.println("# Falha ao enviar Telegram");
    }

    if (millis() - lastPoll > 3000) {
      int n = bot->getUpdates(bot->last_message_received + 1);
      while (n > 0) {
        for (int i = 0; i < n; i++) handleCommand(bot, bot->messages[i]);
        n = bot->getUpdates(bot->last_message_received + 1);
      }
      lastPoll = millis();
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// =================================================================================
// --- CSI E TRÁFEGO ---
// =================================================================================
// Callback do CSI (roda na task do Wi-Fi: mantenha leve)
static void csiCallback(void* ctx, wifi_csi_info_t* info) {
  if (!info || !info->buf || info->len < 128) return;
  if (memcmp(info->mac, apMac, 6) != 0) return;   // só pacotes do roteador
  CsiFrame f;
  memcpy(f.buf, info->buf, 128);
  f.rssi = info->rx_ctrl.rssi;
  xQueueSend(csiQueue, &f, 0);                    // descarta se a fila estiver cheia
}

static void startPing() {
  esp_ping_config_t pc = ESP_PING_DEFAULT_CONFIG();
  ipaddr_aton(WiFi.gatewayIP().toString().c_str(), &pc.target_addr);
  pc.count           = ESP_PING_COUNT_INFINITE;
  pc.interval_ms     = PING_INTERVAL;
  pc.timeout_ms      = 1000;
  pc.task_stack_size = 4096;

  esp_ping_callbacks_t cbs = {};
  esp_ping_handle_t handle;
  if (esp_ping_new_session(&pc, &cbs, &handle) == ESP_OK) {
    esp_ping_start(handle);
    Serial.printf("# Ping iniciado em %s a cada %d ms\n",
                  WiFi.gatewayIP().toString().c_str(), PING_INTERVAL);
  } else {
    logEvent("ERRO ao iniciar ping no gateway");
  }
}

static void startCsi() {
  wifi_csi_config_t c = {};
  c.lltf_en           = true;
  c.htltf_en          = false;
  c.stbc_htltf2_en    = false;
  c.ltf_merge_en      = true;
  c.channel_filter_en = false;
  c.manu_scale        = false;
  c.shift             = 0;

  esp_err_t e1 = esp_wifi_set_csi_config(&c);
  esp_err_t e2 = esp_wifi_set_csi_rx_cb(csiCallback, nullptr);
  esp_err_t e3 = esp_wifi_set_csi(true);
  if (e1 || e2 || e3) logEvent("ERRO ao habilitar CSI (%d %d %d). Placa/core suporta CSI?", e1, e2, e3);
  else Serial.println("# CSI habilitado");
}

// =================================================================================
// --- CALIBRAÇÃO E DETECÇÃO ---
// =================================================================================
static void resetWindow() {
  memset(sumA, 0, sizeof(sumA));
  memset(sumSq, 0, sizeof(sumSq));
  winPos = winCount = 0;
  metricEma = 0;
}

static void applySensitivity() {
  if (calibrating) return;
  threshold = max(calMean + cfg.sens * calStd, calMean * 1.1f);
}

static void startCalibration() {
  calibrating = true;
  motion = false;
  digitalWrite(LED_PIN, LOW);
  calibStart = millis();
  calSum = calSumSq = 0;
  calN = 0;
  resetWindow();
  logEvent("Calibração iniciada (%d s) - saia do cômodo / fique parado", CALIB_SECS);
}

static void finishCalibration() {
  calMean = calSum / calN;
  calStd  = sqrt(max(0.0, calSumSq / calN - (double)calMean * calMean));
  calibrating = false;
  threshold = max(calMean + cfg.sens * calStd, calMean * 1.3f);
  logEvent("Calibração OK: média=%.4f desvio=%.4f limiar=%.4f (%u amostras)",
           calMean, calStd, (float)threshold, calN);
  tgSend("🧭 Calibração concluída em " + cfgGet().local + ". Monitorando movimento.", true);
}

static void onMotionStart(uint32_t now, float metric) {
  motion = true;
  motionStartMs = now;
  motionPeak = metric;
  countEvent();
  float ratio = metric / threshold;
  logEvent("MOVIMENTO detectado (intensidade %.1fx o limiar)", ratio);

  Config c = cfgGet();
  if (c.notify && (lastNotifyMs == 0 || now - lastNotifyMs >= c.cooldown * 1000UL)) {
    lastNotifyMs = now;
    String msg = "🚶 MOVIMENTO DETECTADO\n\n";
    msg += "📍 Local: " + c.local + "\n";
    msg += "🕐 Horário: " + timestamp() + "\n";
    msg += "📊 Intensidade: " + String(ratio, 1) + "x o limiar\n";
    msg += "🔢 Eventos hoje: " + String(eventsToday);
    tgSend(msg);
  }
}

static void onMotionEnd(uint32_t now) {
  motion = false;
  float dur = (now - motionStartMs - HOLD_MS) / 1000.0f;
  logEvent("Movimento encerrado: %.1f s, pico %.1fx o limiar", max(dur, 0.0f), motionPeak / threshold);
}

// Processamento de um pacote CSI
static void processFrame(const CsiFrame& f) {
  lastRssi = f.rssi;

  // 1) Amplitude por subportadora, normalizada pela média do pacote
  //    (remove variações de ganho automático/AGC do rádio)
  float a[64];
  float mean = 0;
  for (int k = 0; k < nSub; k++) {
    int i = subIdx[k];
    float im = f.buf[2 * i];
    float re = f.buf[2 * i + 1];
    a[k] = sqrtf(re * re + im * im);
    mean += a[k];
  }
  mean /= nSub;
  if (mean < 1e-3f) return;
  for (int k = 0; k < nSub; k++) a[k] /= mean;

  // 2) Atualiza janela deslizante (somas incrementais)
  if (winCount == WIN) {
    for (int k = 0; k < nSub; k++) {
      float old = amp[winPos][k];
      sumA[k]  -= old;
      sumSq[k] -= old * old;
    }
  } else {
    winCount++;
  }
  for (int k = 0; k < nSub; k++) {
    amp[winPos][k] = a[k];
    sumA[k]  += a[k];
    sumSq[k] += a[k] * a[k];
  }
  winPos = (winPos + 1) % WIN;
  if (winCount < WIN) return;

  // 3) Métrica: desvio padrão médio entre as subportadoras
  float metric = 0;
  for (int k = 0; k < nSub; k++) {
    float m = sumA[k] / WIN;
    float var = sumSq[k] / WIN - m * m;
    metric += sqrtf(max(0.0f, var));
  }
  metric /= nSub;
  metricEma = (metricEma == 0) ? metric : 0.8f * metricEma + 0.2f * metric;
  float me = metricEma;

  uint32_t now = millis();

  // 4) Calibração ou detecção
  if (calibrating) {
    calSum += me;
    calSumSq += (double)me * me;
    calN++;
    if (now - calibStart > CALIB_SECS * 1000UL && calN > 100) finishCalibration();
  } else {
    if (me > threshold) {
      lastMotionMs = now;
      if (!motion) onMotionStart(now, me);
      if (me > motionPeak) motionPeak = me;
    } else if (motion && now - lastMotionMs > HOLD_MS) {
      onMotionEnd(now);
    }
    digitalWrite(LED_PIN, motion ? HIGH : LOW);
  }

  // 5) Saída para o Serial Plotter
  if (++frameCounter % PRINT_EVERY == 0) {
    float thrPlot = calibrating ? 0 : threshold;
    Serial.printf("metrica:%.4f,limiar:%.4f,movimento:%.4f\n",
                  me, thrPlot, motion ? thrPlot * 1.5f : 0.0f);
  }
}

// =================================================================================
// --- PAINEL WEB ---
// =================================================================================
static const char PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="pt-BR"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Rastreador de Movimento Wi-Fi</title>
<style>
body{font-family:system-ui,sans-serif;background:#0f1419;color:#e6e6e6;margin:0;padding:16px;max-width:760px;margin:auto}
h1{font-size:1.3em}h2{font-size:1.05em;margin-top:28px;border-bottom:1px solid #2a323c;padding-bottom:6px}
.card{background:#182029;border-radius:10px;padding:14px;margin:10px 0}
#estado{font-size:1.6em;font-weight:700}.ok{color:#4cd07d}.mov{color:#ff5c5c}.cal{color:#f5c542}
#info{color:#9aa5b1;font-size:.9em;margin-top:6px}
canvas{width:100%;height:140px;background:#0f1419;border-radius:6px;margin-top:10px}
label{display:block;margin:10px 0 4px;color:#9aa5b1;font-size:.9em}
input[type=text],input[type=password],input[type=number]{width:100%;box-sizing:border-box;padding:8px;border-radius:6px;border:1px solid #2a323c;background:#0f1419;color:#e6e6e6}
button{background:#2f6fde;color:#fff;border:0;border-radius:6px;padding:9px 14px;margin:8px 6px 0 0;cursor:pointer}
button.sec{background:#2a323c}button.danger{background:#a33}
pre{background:#0f1419;padding:10px;border-radius:6px;max-height:320px;overflow:auto;font-size:.8em;white-space:pre-wrap}
.leg{font-size:.8em;color:#9aa5b1}.leg b{display:inline-block;width:10px;height:3px;vertical-align:middle;margin:0 4px 0 10px}
</style></head><body>
<h1>📡 Rastreador de Movimento Wi-Fi</h1>

<div class="card">
<div id="estado">...</div><div id="info"></div>
<canvas id="g" height="140"></canvas>
<div class="leg"><b style="background:#4ea1ff"></b>métrica<b style="background:#ff5c5c"></b>limiar</div>
<form method="post" action="/recalibrar" style="display:inline"><button class="sec">🧭 Recalibrar</button></form>
<form method="post" action="/testar" style="display:inline"><button class="sec">📨 Testar Telegram</button></form>
</div>

<h2>🔔 Notificações</h2>
<form method="post" action="/salvar" class="card">
<label>Nome do local</label><input type="text" name="local" value="%LOCAL%" maxlength="40">
<label>Token do bot do Telegram (%TOKEN%)</label><input type="password" name="token" placeholder="deixe vazio para manter o atual" autocomplete="off">
<label>Chat ID do Telegram</label><input type="text" name="chat" value="%CHAT%">
<label><input type="checkbox" name="notify" %NOTIFY%> Enviar alertas de movimento</label>
<label>Intervalo mínimo entre alertas (segundos)</label><input type="number" name="cooldown" min="0" max="86400" value="%COOLDOWN%">
<label>Sensibilidade K (1 a 15, menor = mais sensível)</label><input type="number" name="sens" min="1" max="15" step="0.5" value="%SENS%">
<button>💾 Salvar</button>
</form>

<h2>📜 Registro</h2>
<div class="card">
<pre id="log">carregando...</pre>
<a href="/registro" download="registro.txt"><button class="sec" type="button">⬇️ Baixar</button></a>
<form method="post" action="/limpar" style="display:inline" onsubmit="return confirm('Apagar todo o registro?')"><button class="danger">🗑️ Limpar</button></form>
</div>

<script>
const pts=[],E=document.getElementById('estado'),I=document.getElementById('info'),L=document.getElementById('log');
async function upd(){try{const s=await(await fetch('/api/status')).json();
E.textContent=s.calibrando?'🧭 CALIBRANDO':(s.movimento?'🚶 MOVIMENTO':'✅ Parado');
E.className=s.calibrando?'cal':(s.movimento?'mov':'ok');
I.textContent=`métrica ${s.metrica.toFixed(4)} · limiar ${s.limiar?s.limiar.toFixed(4):'-'} · RSSI ${s.rssi} dBm · eventos hoje ${s.hoje} · online ${s.uptime}`;
pts.push([s.metrica,s.limiar]);if(pts.length>120)pts.shift();draw();}catch(e){E.textContent='⚠️ sem conexão';E.className='cal';}}
function draw(){const c=document.getElementById('g'),x=c.getContext('2d'),w=c.width=c.clientWidth,h=c.height;
const mx=Math.max(...pts.map(p=>Math.max(p[0],p[1])))*1.2||1;
const ln=(i,col)=>{x.strokeStyle=col;x.lineWidth=2;x.beginPath();pts.forEach((p,k)=>{const X=k*w/119,Y=h-p[i]/mx*h;k?x.lineTo(X,Y):x.moveTo(X,Y)});x.stroke()};
ln(0,'#4ea1ff');if(pts.some(p=>p[1]))ln(1,'#ff5c5c');}
async function log(){try{L.textContent=await(await fetch('/registro')).text();L.scrollTop=L.scrollHeight;}catch(e){}}
upd();log();setInterval(upd,1000);setInterval(log,10000);
</script>
</body></html>)HTML";

static bool auth() {
  if (server.authenticate(PAINEL_USUARIO, PAINEL_SENHA)) return true;
  server.requestAuthentication(BASIC_AUTH, "Rastreador");
  return false;
}

static void redirectHome() {
  server.sendHeader("Location", "/");
  server.send(303);
}

static String htmlAttr(String s) {
  s.replace("&", "&amp;"); s.replace("\"", "&quot;"); s.replace("<", "&lt;"); s.replace(">", "&gt;");
  return s;
}

static void setupWeb() {
  server.on("/", HTTP_GET, [] {
    if (!auth()) return;
    Config c = cfgGet();
    String p = FPSTR(PAGE);
    p.replace("%LOCAL%", htmlAttr(c.local));
    p.replace("%CHAT%", htmlAttr(c.tgChat));
    p.replace("%TOKEN%", c.tgToken.length() >= 20 ? "configurado: ..." + htmlAttr(c.tgToken.substring(c.tgToken.length() - 4)) : "não configurado");
    p.replace("%NOTIFY%", c.notify ? "checked" : "");
    p.replace("%COOLDOWN%", String(c.cooldown));
    p.replace("%SENS%", String(c.sens, 1));
    server.send(200, "text/html; charset=utf-8", p);
  });

  server.on("/api/status", HTTP_GET, [] {
    if (!auth()) return;
    char b[256];
    snprintf(b, sizeof b,
             "{\"calibrando\":%s,\"movimento\":%s,\"metrica\":%.5f,\"limiar\":%.5f,"
             "\"rssi\":%d,\"hoje\":%u,\"total\":%u,\"uptime\":\"%s\"}",
             calibrating ? "true" : "false", motion ? "true" : "false",
             (float)metricEma, calibrating ? 0.0f : (float)threshold,
             (int)lastRssi, (unsigned)eventsToday, (unsigned)eventsTotal, uptimeStr().c_str());
    server.send(200, "application/json", b);
  });

  server.on("/registro", HTTP_GET, [] {
    if (!auth()) return;
    server.send(200, "text/plain; charset=utf-8", logTail(8000));
  });

  server.on("/salvar", HTTP_POST, [] {
    if (!auth()) return;
    Config c = cfgGet();
    String tok = server.arg("token"); tok.trim();
    if (tok.length() > 0) c.tgToken = tok;
    c.tgChat = server.arg("chat");   c.tgChat.trim();
    c.local  = server.arg("local");  c.local.trim();
    if (c.local.length() == 0) c.local = NOME_LOCAL;
    c.notify   = server.hasArg("notify");
    c.cooldown = constrain(server.arg("cooldown").toInt(), 0L, 86400L);
    c.sens     = constrain(server.arg("sens").toFloat(), 1.0f, 15.0f);
    cfgSave(c);
    reqApplySens = true;
    tgReconfig = true;
    logEvent("Configuração alterada pelo painel (notificações %s, K=%.1f)", c.notify ? "ativas" : "silenciadas", c.sens);
    redirectHome();
  });

  server.on("/recalibrar", HTTP_POST, [] { if (!auth()) return; reqCalibrate = true; redirectHome(); });
  server.on("/testar", HTTP_POST, [] {
    if (!auth()) return;
    tgSend("📨 Teste do painel: notificações funcionando!\n📍 " + cfgGet().local, true);
    redirectHome();
  });
  server.on("/limpar", HTTP_POST, [] {
    if (!auth()) return;
    logClear();
    logEvent("Registro limpo pelo painel");
    redirectHome();
  });

  server.begin();
}

// =================================================================================
// --- SETUP E LOOP ---
// =================================================================================
void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  delay(500);

  for (int i = 2; i < 64; i++)
    if (!(i >= 27 && i <= 37)) subIdx[nSub++] = i;

  cfgMutex = xSemaphoreCreateMutex();
  logMutex = xSemaphoreCreateMutex();
  csiQueue = xQueueCreate(64, sizeof(CsiFrame));
  tgQueue  = xQueueCreate(8, sizeof(OutMsg));

  fsOk = LittleFS.begin(true);
  if (!fsOk) Serial.println("# AVISO: LittleFS indisponível, registro desativado");
  cfgLoad();

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.setSleep(false);              // essencial: sem power-save o rádio recebe tudo
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("# Conectando");
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial.print(".");
    if (millis() - t0 > 60000) { Serial.println("\n# Sem Wi-Fi, reiniciando"); ESP.restart(); }
  }
  Serial.printf("\n# Conectado! IP=%s canal=%d RSSI=%d\n",
                WiFi.localIP().toString().c_str(), WiFi.channel(), WiFi.RSSI());

  configTime(FUSO_HORARIO * 3600, 0, "pool.ntp.org", "time.google.com");
  for (int i = 0; i < 20 && !timeSynced(); i++) delay(250);

  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
  setupWeb();

  memcpy(apMac, WiFi.BSSID(), 6);
  startCsi();
  startPing();

  xTaskCreate(telegramTask, "telegram", 12288, nullptr, 1, nullptr);

  logEvent("Sistema iniciado - IP %s, RSSI %d dBm", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  tgSend("✅ Rastreador online em " + cfgGet().local + "\n🌐 Painel: http://" + WiFi.localIP().toString() +
         " (ou http://" + HOSTNAME + ".local)\n🧭 Calibrando por " + String(CALIB_SECS) + " s, deixe o cômodo vazio.", true);
  startCalibration();
}

void loop() {
  CsiFrame f;
  while (xQueueReceive(csiQueue, &f, pdMS_TO_TICKS(5)) == pdTRUE) processFrame(f);

  server.handleClient();

  if (reqCalibrate) { reqCalibrate = false; startCalibration(); }
  if (reqApplySens) { reqApplySens = false; applySensitivity(); }

  if (Serial.available()) {
    char c = Serial.read();
    if (c == 'r') startCalibration();
    if (c == '+' || c == '-') {
      Config k = cfgGet();
      k.sens = constrain(k.sens + ((c == '+') ? -0.5f : 0.5f), 1.0f, 15.0f);  // '+' = mais sensível
      cfgSave(k);
      applySensitivity();
      Serial.printf("# Sensibilidade K=%.1f limiar=%.4f\n", k.sens, (float)threshold);
    }
  }

  if (WiFi.status() != WL_CONNECTED) {
    logEvent("Wi-Fi caiu, reiniciando");
    delay(1000);
    ESP.restart();
  }
}
