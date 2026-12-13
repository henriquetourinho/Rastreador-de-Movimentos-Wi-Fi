# Rastreador de Movimento Wi-Fi 📡🚶

[![License: GPL-3.0](https://img.shields.io/badge/License-GPL%203.0-blue.svg)](https://opensource.org/licenses/GPL-3.0)

**Rastreador de Movimento Wi-Fi** é um detector de presença e movimento que usa **apenas as ondas do Wi-Fi do seu roteador** e um ESP32 comum. Sem câmera, sem sensor PIR, sem nenhum equipamento visível apontado para o ambiente.

O corpo humano é feito majoritariamente de água, e água absorve e reflete sinais de 2,4 GHz. Quando alguém se move, os caminhos que o sinal faz entre o roteador e o ESP32 mudam, e o ESP32 percebe isso lendo o **CSI (Channel State Information)**: o "raio-X" de cada pacote Wi-Fi em dezenas de frequências diferentes.

É a sentinela invisível para quem quer saber se há movimento em um ambiente sem instalar nada que chame atenção, ideal para:
- Residências que querem detecção discreta, sem câmeras
- Espaços onde privacidade é inegociável (quartos, banheiros, consultórios)
- Makers, estudantes e pesquisadores de sensoriamento por RF
- Complemento a sistemas de alarme já existentes (como o [Sentinela](https://github.com/henriquetourinho/sentinela))
- Qualquer ambiente com um roteador Wi-Fi e uma tomada USB

---

## 📦 O que o Rastreador faz

- 📶 **Detecção por CSI:** Lê amplitude do sinal em ~51 subportadoras OFDM de cada pacote vindo do roteador. Muito mais sensível que o simples RSSI.
- 🔁 **Tráfego garantido:** Faz ping contínuo no gateway (~100 pacotes/s), então a detecção funciona mesmo com a rede ociosa.
- 🧠 **Calibração automática:** Nos primeiros 15 segundos aprende como é o ambiente parado e define o limiar sozinho.
- 🎚️ **Sensibilidade ajustável:** Comandos `+` e `-` pela serial, sem regravar o firmware.
- 🛡️ **Imune a variações de ganho:** Normaliza cada pacote pela média, eliminando falsos positivos do AGC do rádio.
- ⏱️ **Histerese temporal:** Mantém o estado "movimento" por 2 segundos após o último pico, evitando piscadas.
- 💡 **LED indicador:** O LED onboard acende enquanto houver movimento.
- 📱 **Notificações no Telegram:** Alerta instantâneo com local, horário, intensidade e contador de eventos do dia, com intervalo mínimo configurável para não virar spam.
- 🎮 **Controle pelo bot:** `/status`, `/registro`, `/calibrar`, `/silenciar`, `/ativar`, `/sensibilidade`, `/intervalo`. Só o seu Chat ID é atendido.
- 📜 **Registro persistente:** Todo evento (movimento, duração, calibração, comandos, quedas) é gravado na flash com horário NTP e rotação automática.
- 🌐 **Painel web:** `http://rastreador.local` com gráfico ao vivo, cadastro das notificações (token, Chat ID, local, intervalo, sensibilidade) e visualização/download do registro. Protegido por senha.
- 📈 **Visualização em tempo real:** Saída pronta para o Serial Plotter da Arduino IDE.
- 🔄 **Auto-recuperação:** Reinicia sozinho se o Wi-Fi cair.
- 🧩 **Zero componentes extras:** Só o ESP32 e um cabo USB.

---

## 🎯 Casos de Uso Reais

### 1. Privacidade em Ambientes Íntimos
**Cenário:** Uma família quer acender luzes automaticamente no corredor e no banheiro à noite, mas se recusa a instalar câmeras ou sensores com "olho" dentro de casa.

**Configuração:**
- ESP32 em uma tomada USB no fim do corredor
- Roteador na sala, do outro lado
- Sensibilidade padrão (K=4.0)

**Evento real:**
Às 2h da manhã, alguém atravessa o corredor. A métrica de CSI sobe acima do limiar em menos de meio segundo e o LED acende. Com uma pequena adaptação no código (um relé no lugar do LED), a luz do corredor liga.

**Resultado:** Automação por presença sem nenhuma imagem capturada. Nada a vazar, nada a hackear.

---

### 2. Alerta Complementar ao Sentinela
**Cenário:** Uma sede de coletivo já usa o [Sentinela](https://github.com/henriquetourinho/sentinela) com sensores PIR. Mas sensores PIR são visíveis e podem ser cobertos por um invasor que conheça o local.

**Configuração:**
- Rastreador escondido dentro de um móvel, sem linha de visão para nada
- Roteador da própria sede como transmissor
- Serial ligada a um Raspberry Pi que registra os eventos

**Evento real:**
Um invasor cobre o sensor PIR da entrada com fita. Ao atravessar a sala, ele passa entre o roteador e o ESP32. O Rastreador detecta a perturbação no sinal mesmo sem nenhuma linha de visão.

**Resultado:** Uma segunda camada de detecção que não pode ser vista nem coberta, porque ela não "olha" para nada.

---

### 3. Laboratório de Sensoriamento por RF
**Cenário:** Uma professora de telecomunicações quer mostrar na prática como sinais OFDM são afetados pelo ambiente, mas equipamentos de SDR custam caro.

**Configuração:**
- Um ESP32 por grupo de alunos (menos de R$ 40 cada)
- Roteador do laboratório
- Serial Plotter projetado no quadro

**Evento real:**
Os alunos veem a linha da métrica ficar estável com a sala parada e disparar quando um colega levanta e caminha. Depois, modificam o código para imprimir subportadoras individuais e observam que frequências diferentes reagem de forma diferente.

**Resultado:** Uma aula de propagação de RF, multipercurso e OFDM com hardware de baixíssimo custo.

---

### 4. Monitoramento de Idosos que Moram Sozinhos
**Cenário:** Uma filha mora longe da mãe idosa. Quer saber se há atividade normal na casa ao longo do dia, mas a mãe não aceita câmeras.

**Configuração:**
- ESP32 na sala, entre o quarto e a cozinha
- Roteador da própria casa
- Alertas no Telegram da filha e `/registro` para ver o histórico do dia

**Evento real:**
Num dia comum, o rastreador registra movimento a cada poucos minutos. Num domingo, passam 4 horas sem nenhum movimento detectado durante o dia. A filha liga e descobre que a mãe teve uma queda de pressão.

**Resultado:** Cuidado à distância respeitando a dignidade e a privacidade de quem é cuidado.

---

## 🔧 Funcionamento Técnico Detalhado

O Rastreador opera em **6 camadas** de processamento a cada pacote recebido:

### Camada 1: Geração de Tráfego

**Sem pacotes, sem detecção.**

O roteador sozinho envia só ~10 beacons por segundo. Para ter uma amostragem rica, o ESP32 faz ping no gateway a cada 10 ms usando o componente nativo `esp_ping`. Cada resposta do roteador é um pacote com CSI novo.

```cpp
cfg.count       = ESP_PING_COUNT_INFINITE;
cfg.interval_ms = PING_INTERVAL;   // 10 ms -> ~100 pacotes/s
```

### Camada 2: Captura do CSI

**O raio-X de cada pacote.**

O ESP32 entrega, para cada pacote, 64 pares `(imaginário, real)` do campo LLTF. Filtramos apenas pacotes cujo MAC de origem é o do roteador e descartamos subportadoras nulas (DC e bandas de guarda), ficando com **51 subportadoras úteis**.

O callback roda na task do Wi-Fi, então só copia os dados para uma fila do FreeRTOS. O processamento pesado acontece no `loop()`.

### Camada 3: Amplitude Normalizada

**Removendo o ruído do próprio rádio.**

Amplitude de cada subportadora: `|H| = √(real² + imag²)`.

O rádio ajusta o ganho automaticamente (AGC), o que faria todas as amplitudes subirem ou descerem juntas sem ninguém se mexer. Por isso cada pacote é dividido pela sua amplitude média. O que sobra é a **forma** do canal, que só muda quando o ambiente muda.

### Camada 4: Variância em Janela Deslizante

**Parado = estável. Movimento = oscilação.**

Para cada subportadora mantemos uma janela dos últimos 50 pacotes (~0,5 s) com somas incrementais (custo O(1) por pacote). A métrica é o **desvio padrão médio entre todas as subportadoras**, suavizado por média móvel exponencial.

```cpp
float var = sumSq[k] / WIN - m * m;
metric += sqrtf(max(0.0f, var));
```

### Camada 5: Calibração Automática

**Cada ambiente é único.**

Durante 15 segundos com o cômodo vazio, o sistema mede a média e o desvio da métrica. O limiar fica em:

```
limiar = média + K × desvio      (K = SENSIBILIDADE, padrão 4.0)
```

Com piso mínimo de `1,3 × média`, para ambientes extremamente estáveis.

### Camada 6: Decisão com Histerese

**Sem piscar, sem falso alarme isolado.**

Ultrapassou o limiar: entra em estado de movimento, acende o LED e gera um evento. O estado só volta a "parado" depois de 2 segundos seguidos abaixo do limiar, e então a duração e o pico do movimento vão para o registro.

### Camada 7: Notificação Telegram em Task Dedicada

**Avisar sem perder pacotes.**

Cada chamada HTTPS ao Telegram leva ~1 segundo. Se rodasse no loop principal, a detecção ficaria cega nesse tempo. Por isso o bot roda numa **task FreeRTOS separada**: o loop só coloca a mensagem numa fila e segue processando CSI.

```
🚶 MOVIMENTO DETECTADO

📍 Local: Sala
🕐 Horário: 13/12/2026 21:04:11
📊 Intensidade: 2.3x o limiar
🔢 Eventos hoje: 5
```

Comandos de qualquer Chat ID diferente do cadastrado recebem `⛔ Acesso negado` e a tentativa é registrada.

### Camada 8: Registro e Painel Web

**Memória do que aconteceu.**

Os eventos são gravados em `/registro.log` na flash (LittleFS), com horário sincronizado via NTP. Ao passar de 32 KB o arquivo é rotacionado para `/registro.old`. As configurações ficam na NVS e sobrevivem a reinícios e regravações.

```
13/12/2026 21:04:11 | MOVIMENTO detectado (intensidade 2.3x o limiar)
13/12/2026 21:04:19 | Movimento encerrado: 6.2 s, pico 3.1x o limiar
13/12/2026 22:10:02 | Notificações silenciadas via Telegram
```

---

## 🛡️ Arquitetura do Sinal

```
  ┌──────────┐    pacotes Wi-Fi (2,4 GHz)     ┌──────────┐
  │ Roteador │ ─────────────────────────────▶ │  ESP32   │
  └──────────┘      ╲                ╱        └────┬─────┘
                     ╲   🚶 pessoa  ╱               │
                      ╲  (reflete e ╱               ▼
                       ╲ absorve)  ╱        CSI → amplitude
                        ╲________╱          → normalização
                     multipercurso          → variância
                                            → limiar → LED
```

**Princípio fundamental:** Você não precisa ver uma pessoa para saber que ela se moveu. Basta perceber o que ela faz com as ondas que já estão no ar.

---

## ⚠️ AVISO IMPORTANTE

Este projeto detecta **movimento**, não identifica nem localiza pessoas.

- 📍 **Não dá posição exata:** Ele sabe *que* algo se moveu, não *onde* nem *quem*
- 🧍 **Pessoa totalmente parada não é detectada:** Alguém dormindo imóvel pode não alterar o sinal o suficiente
- 🐕 **Animais e objetos também disparam:** Cachorros, ventiladores de teto e cortinas balançando mexem no sinal
- 📶 **Só 2,4 GHz:** O ESP32 não conecta em redes de 5 GHz
- 🔄 **Recalibre se mudar o ambiente:** Mover móveis, o roteador ou o ESP32 muda o "normal" (digite `r` na serial)
- 🧪 **Teste antes de confiar:** Ajuste a sensibilidade com o ambiente real antes de usar para qualquer coisa importante
- ⚖️ **Use com ética:** Monitore apenas ambientes seus ou com consentimento de quem os ocupa

---

## ⚙️ Requisitos

### Hardware
- ESP32 DevKit (ESP32, ESP32-S2, ESP32-S3 ou ESP32-C3)
  - A maioria das placas já tem **antena embutida na PCB** (o zigue-zague dourado). Não precisa de antena externa.
  - Placas só com conector U.FL/IPEX **precisam** de antena externa.
- Cabo USB **de dados** (alguns cabos só carregam)
- Roteador Wi-Fi com rede **2,4 GHz** ativa

> ESP32-C5 e ESP32-C6 usam uma estrutura diferente de configuração de CSI e ainda não são suportados.

### Software
- `arduino-cli` (recomendado) ou Arduino IDE 2.x
- Core **esp32 by Espressif** (testado na 4.0.0)
- Bibliotecas:
  - `UniversalTelegramBot`
  - `ArduinoJson`
  - `WebServer`, `LittleFS`, `Preferences`, `ESPmDNS` (built-in)
- Um bot do Telegram (crie com o [@BotFather](https://t.me/BotFather)) e o seu Chat ID ([@userinfobot](https://t.me/userinfobot))

---

## 🚀 Como Usar

Grave, calibre e observe.

**1. Clone o repositório oficial:**
```bash
git clone https://github.com/henriquetourinho/rastreador-movimento-wifi.git
cd rastreador-movimento-wifi
```

**2. Configure suas credenciais:**
```bash
cp rastreador_movimento_wifi/config_example.h rastreador_movimento_wifi/config.h
nano rastreador_movimento_wifi/config.h   # Wi-Fi, token do bot, Chat ID, senha do painel
```

> O `config.h` está no `.gitignore`: seu token e senhas nunca vão para o GitHub.

**3. Instale as ferramentas (Linux, via terminal):**
```bash
mkdir -p ~/.local/bin
curl -fsSL https://downloads.arduino.cc/arduino-cli/arduino-cli_latest_Linux_64bit.tar.gz | tar xz -C ~/.local/bin arduino-cli
arduino-cli config init --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index
arduino-cli core install esp32:esp32
arduino-cli lib install UniversalTelegramBot ArduinoJson
sudo usermod -aG dialout $USER   # permissão na porta USB (faça logout/login depois)
```

**4. Compile e grave no ESP32:**
```bash
FQBN=esp32:esp32:esp32:PartitionScheme=min_spiffs
arduino-cli compile --fqbn $FQBN rastreador_movimento_wifi
arduino-cli upload  --fqbn $FQBN -p /dev/ttyUSB0 rastreador_movimento_wifi
arduino-cli monitor -p /dev/ttyUSB0 -c baudrate=115200
```

> **Arduino IDE:** placa **ESP32 Dev Module**, `Partition Scheme: Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)`. O esquema padrão deixa o firmware em 96% da flash.
>
> Se travar em `Connecting...`, segure o botão **BOOT** da placa.

**5. Calibre:**

Abra `Ferramentas → Serial Plotter` em **115200**. Nos primeiros **15 segundos**, saia do cômodo ou fique completamente parado.
```
# Conectado! IP=192.168.0.42 canal=6 RSSI=-48
# CSI habilitado
# Ping iniciado em 192.168.0.1 a cada 10 ms
# 13/12/2026 21:00:05 | Sistema iniciado - IP 192.168.0.42, RSSI -48 dBm
# 13/12/2026 21:00:05 | Calibração iniciada (15 s) - saia do cômodo / fique parado
# 13/12/2026 21:00:21 | Calibração OK: média=0.0213 desvio=0.0019 limiar=0.0289 (1480 amostras)
```

No Telegram chega `✅ Rastreador online` com o endereço do painel, e depois `🧭 Calibração concluída`.

**6. Teste:**
- Caminhe entre o roteador e o ESP32
- A linha `metrica` deve passar a linha `limiar` e o LED azul deve acender
- Ajuste com `+` / `-` na serial, `/sensibilidade` no Telegram ou pelo painel
- Abra `http://rastreador.local` (ou o IP mostrado) e entre com usuário/senha do `config.h`

---

## 📍 Posicionamento Estratégico

Para máxima eficácia:

- **Distância ideal:** 3 a 5 metros entre roteador e ESP32
- **Zona de detecção:** O caminho **entre** os dois é a área mais sensível
- **Altura:** ESP32 entre 0,8 m e 1,5 m do chão (altura do tronco)
- **Evite:** Ventiladores, ar-condicionado com aletas móveis, cortinas perto de janelas abertas, aquários com bomba

**Regra de ouro:** Coloque o ESP32 de forma que a pessoa precise **cruzar a linha** entre ele e o roteador para chegar onde importa.

---

## 🔍 Comandos e Parâmetros

### Telegram
| Comando | Descrição |
|---------|-----------|
| `/start` ou `/ajuda` | Lista de comandos |
| `/status` | Estado, métrica, limiar, eventos, RSSI, IP, uptime |
| `/registro` | Últimos eventos do registro |
| `/calibrar` | Recalibrar (saia do cômodo antes) |
| `/silenciar` | Pausar alertas (o registro continua) |
| `/ativar` | Retomar alertas |
| `/sensibilidade N` | K do limiar, de 1 a 15 |
| `/intervalo N` | Segundos mínimos entre dois alertas |
| `/ping` | Testar conexão |

### Painel Web (`http://rastreador.local`)
| Área | O que faz |
|------|-----------|
| **Status** | Estado ao vivo, gráfico métrica × limiar, RSSI, eventos do dia |
| **Notificações** | Cadastro de token, Chat ID, nome do local, liga/desliga alertas, intervalo e sensibilidade |
| **Registro** | Visualizar, baixar e limpar o histórico de eventos |
| **Botões** | Recalibrar e enviar mensagem de teste no Telegram |

### Comandos pela Serial
| Comando | Descrição |
|---------|-----------|
| `r` | Recalibrar (saia do cômodo antes) |
| `+` | Mais sensível (diminui K em 0,5) |
| `-` | Menos sensível (aumenta K em 0,5) |

### Parâmetros no Código
| Parâmetro | Padrão | Descrição |
|-----------|--------|-----------|
| `LED_PIN` | `2` | Pino do LED indicador |
| `PING_INTERVAL` | `10` | ms entre pings (taxa de amostragem) |
| `WIN` | `50` | Tamanho da janela deslizante (pacotes) |
| `CALIB_SECS` | `15` | Duração da calibração |
| `HOLD_MS` | `2000` | Tempo mantendo "movimento" após o último pico |
| `PRINT_EVERY` | `5` | Imprime 1 a cada N pacotes |
| `LOG_MAX` | `32 KB` | Tamanho do registro antes de rotacionar |

### Saída para o Serial Plotter
| Série | Significado |
|-------|-------------|
| `metrica` | Nível de perturbação do sinal |
| `limiar` | Linha de corte calculada na calibração |
| `movimento` | Degrau que sobe quando há movimento |

---

## 🩺 Solução de Problemas

| Sintoma | Causa provável | Solução |
|---------|----------------|---------|
| Fica em `Conectando....` | Rede 5 GHz ou senha errada | Use a rede 2,4 GHz, confira SSID/senha |
| `ERRO ao habilitar CSI` | Placa C5/C6 ou core antigo | Use ESP32/S3/C3 e atualize o core |
| Métrica sempre zero | Nenhum pacote do roteador | Confira o IP do gateway na serial |
| Dispara o tempo todo | Calibrou com gente mexendo | Digite `r` com o cômodo vazio, ou `-` |
| Nunca dispara | Pessoa longe da linha roteador↔ESP32 | Reposicione, ou digite `+` |
| Telegram não chega | Token/Chat ID errados, ou nunca deu `/start` no bot | Abra o bot e mande `/start`; use "Testar Telegram" no painel |
| `rastreador.local` não abre | mDNS bloqueado na rede/SO | Use o IP mostrado na serial e no Telegram |
| `Permission denied` em `/dev/ttyUSB0` | Usuário fora do grupo `dialout` | `sudo usermod -aG dialout $USER` e logout/login |

---

## 📜 Licença

Este projeto está licenciado sob a **GPL-3.0 License**. Veja o arquivo `LICENSE` no repositório para mais detalhes.

---

## 🌐 Redes e Contato

- **Autor:** Carlos Henrique Tourinho Santana
- **Website:** [henriquetourinho.com.br](https://henriquetourinho.com.br)
- **Instagram:** [@henrique_ntxa](https://instagram.com/henrique_ntxa)
- **Threads:** [@henrique_ntxa](https://threads.net/@henrique_ntxa)
- **GitHub:** [github.com/henriquetourinho](https://github.com/henriquetourinho)
- **Debian Wiki:** [wiki.debian.org/henriquetourinho](https://wiki.debian.org/henriquetourinho)

---

## 🤝 Apoie o Projeto

Se o Rastreador de Movimento Wi-Fi foi útil para você, considere apoiar para manter a iniciativa gratuita e em expansão:

**Chave Pix:** `poupanca@henriquetourinho.com.br`

---

**Projetos irmãos:**
- [Sentinela](https://github.com/henriquetourinho/sentinela) - Sistema de alerta antecipado com ESP32
- [Destruidor](https://github.com/henriquetourinho/destruidor) - Destruição emergencial de dados
- [Cebolinha](https://github.com/henriquetourinho/cebolinha) - Anonimato sistêmico com Tor
