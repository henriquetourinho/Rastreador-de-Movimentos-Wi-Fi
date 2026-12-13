/*********************************************************************************
 * Rastreador de Movimento Wi-Fi - Arquivo de configuração (EXEMPLO)
 *
 * Copie este arquivo para "config.h" e preencha com seus dados:
 *     cp config_example.h config.h
 *
 * O config.h está no .gitignore: suas senhas e token NUNCA vão para o GitHub.
 * Telegram, local e sensibilidade também podem ser alterados depois pelo
 * painel web (http://rastreador.local) sem regravar o firmware.
 *********************************************************************************/
#pragma once

// --- Wi-Fi (somente rede 2,4 GHz) ---
#define WIFI_SSID        "NOME_DA_SUA_REDE"
#define WIFI_PASS        "SENHA_DA_SUA_REDE"

// --- Telegram ---
// Token: fale com o @BotFather no Telegram -> /newbot
// Chat ID: fale com o @userinfobot para descobrir o seu
#define TELEGRAM_TOKEN   "000000000:SEU_TOKEN_AQUI"
#define TELEGRAM_CHAT_ID "000000000"

// --- Painel web (http://rastreador.local) ---
#define PAINEL_USUARIO   "admin"
#define PAINEL_SENHA     "troque-esta-senha"

// --- Identificação e horário ---
#define NOME_LOCAL       "Sala"     // aparece nas notificações
#define FUSO_HORARIO     -3         // Brasília = -3
