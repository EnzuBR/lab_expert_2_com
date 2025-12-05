/*
 * Modificado para Lab Expert - Bluetooth HID (WASD + LED) - VERSÃO DEBUG
 */

#define BTSTACK_FILE__ "hid_keyboard_demo.c"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "btstack.h"

// --- CONFIGURAÇÃO DE HARDWARE (Confira se bate com sua montagem!) ---
#define PIN_BTN_W 18
#define PIN_BTN_A 17
#define PIN_BTN_S 16
#define PIN_BTN_D 19
#define PIN_LED   15

// --- CÓDIGOS HID ---
#define KEY_NONE 0x00
#define KEY_W    0x1A
#define KEY_A    0x04
#define KEY_S    0x16
#define KEY_D    0x07

// --- ESTADOS ---
static enum {
    APP_BOOTING,
    APP_NOT_CONNECTED,
    APP_CONNECTING,
    APP_CONNECTED
} app_state = APP_BOOTING;

static uint16_t hid_cid;
static btstack_timer_source_t heartbeat_timer;
static btstack_timer_source_t keyboard_timer;

static uint8_t key_to_send = KEY_NONE;
static uint8_t last_sent_key = KEY_NONE;
static bool send_req_pending = false;

// --- DESCRITOR HID ---
#define REPORT_ID 0x01
const uint8_t hid_descriptor_keyboard[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, REPORT_ID,
    0x75, 0x01, 0x95, 0x08, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01, 0x81, 0x02,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x03,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x03,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0xff, 0x05, 0x07, 0x19, 0x00, 0x29, 0xff, 0x81, 0x00,
    0xc0
};

static void send_report(uint8_t keycode){
    uint8_t message[] = {0xa1, REPORT_ID, 0, 0, keycode, 0, 0, 0, 0, 0};
    hid_device_send_interrupt_message(hid_cid, &message[0], sizeof(message));
    printf("DEBUG: Enviado pacote HID com tecla: 0x%02X\n", keycode);
}

static void heartbeat_handler(btstack_timer_source_t * ts){
    if (app_state == APP_CONNECTED) {
        gpio_put(PIN_LED, 1);
    } else {
        gpio_put(PIN_LED, !gpio_get(PIN_LED));
    }
    btstack_run_loop_set_timer(ts, 250);
    btstack_run_loop_add_timer(ts);
}

static void keyboard_poll_handler(btstack_timer_source_t * ts){
    // Leitura dos pinos
    bool w = !gpio_get(PIN_BTN_W);
    bool a = !gpio_get(PIN_BTN_A);
    bool s = !gpio_get(PIN_BTN_S);
    bool d = !gpio_get(PIN_BTN_D);

    // DEBUG: Se apertar qualquer coisa, avisa no terminal
    // Isso serve para saber se a ligação física está certa
    static bool printed_debug = false;
    if (w || a || s || d) {
        if (!printed_debug) {
            printf("HARDWARE: Botao detectado! W:%d A:%d S:%d D:%d\n", w, a, s, d);
            printed_debug = true;
        }
    } else {
        printed_debug = false;
    }

    uint8_t current_key = KEY_NONE;
    if (w) current_key = KEY_W;
    else if (a) current_key = KEY_A;
    else if (s) current_key = KEY_S;
    else if (d) current_key = KEY_D;

    if (current_key != last_sent_key && !send_req_pending) {
        if (app_state == APP_CONNECTED) {
            key_to_send = current_key;
            send_req_pending = true;
            printf("LOGICA: Solicitando envio da tecla 0x%02X...\n", current_key);
            hid_device_request_can_send_now_event(hid_cid);
        } else {
            // Se tentar digitar desconectado, avisa
            if (current_key != KEY_NONE) printf("ERRO: Tentou digitar mas nao esta conectado!\n");
        }
    }

    btstack_run_loop_set_timer(ts, 10);
    btstack_run_loop_add_timer(ts);
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t * packet, uint16_t packet_size){
    UNUSED(channel); UNUSED(packet_size);
    if (packet_type != HCI_EVENT_PACKET) return;
    
    switch (hci_event_packet_get_type(packet)){
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING) return;
            app_state = APP_NOT_CONNECTED;
            printf("BTstack Iniciado.\n");
            break;

        case HCI_EVENT_HID_META:
            switch (hci_event_hid_meta_get_subevent_code(packet)){
                case HID_SUBEVENT_CONNECTION_OPENED:
                    if (hid_subevent_connection_opened_get_status(packet) == ERROR_CODE_SUCCESS) {
                        printf("BLUETOOTH: CONECTADO COM SUCESSO!\n");
                        app_state = APP_CONNECTED;
                        hid_cid = hid_subevent_connection_opened_get_hid_cid(packet);
                    } else {
                        printf("BLUETOOTH: Falha ao conectar.\n");
                        app_state = APP_NOT_CONNECTED;
                    }
                    break;
                case HID_SUBEVENT_CONNECTION_CLOSED:
                    printf("BLUETOOTH: Desconectado.\n");
                    app_state = APP_NOT_CONNECTED;
                    hid_cid = 0;
                    break;
                case HID_SUBEVENT_CAN_SEND_NOW:
                    if (send_req_pending) {
                        send_report(key_to_send);
                        last_sent_key = key_to_send;
                        send_req_pending = false;
                    }
                    break;
            }
            break;
    }
}

int btstack_main(int argc, const char * argv[]){
    (void)argc; (void)argv;
    
    gpio_init(PIN_LED); gpio_set_dir(PIN_LED, GPIO_OUT);
    
    // Configura botões com Pull-Up
    gpio_init(PIN_BTN_W); gpio_set_dir(PIN_BTN_W, GPIO_IN); gpio_pull_up(PIN_BTN_W);
    gpio_init(PIN_BTN_A); gpio_set_dir(PIN_BTN_A, GPIO_IN); gpio_pull_up(PIN_BTN_A);
    gpio_init(PIN_BTN_S); gpio_set_dir(PIN_BTN_S, GPIO_IN); gpio_pull_up(PIN_BTN_S);
    gpio_init(PIN_BTN_D); gpio_set_dir(PIN_BTN_D, GPIO_IN); gpio_pull_up(PIN_BTN_D);

    gap_discoverable_control(1);
    gap_set_class_of_device(0x2540);
    gap_set_local_name("Pico 2 WASD Demo");
    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_ROLE_SWITCH | LM_LINK_POLICY_ENABLE_SNIFF_MODE);
    gap_set_allow_role_switch(true);

    l2cap_init();
    sdp_init();

    static uint8_t hid_service_buffer[300];
    hid_sdp_record_t hid_params = {
        0x2540, 33, 0, 1, 1, 1, 0, 1600, 3200, 3200,
        hid_descriptor_keyboard, sizeof(hid_descriptor_keyboard), "Pico 2 WASD"
    };
    hid_create_sdp_record(hid_service_buffer, sdp_create_service_record_handle(), &hid_params);
    sdp_register_service(hid_service_buffer);

    hid_device_init(0, sizeof(hid_descriptor_keyboard), hid_descriptor_keyboard);
    hid_device_register_packet_handler(&packet_handler);
    
    static btstack_packet_callback_registration_t hci_callback;
    hci_callback.callback = &packet_handler;
    hci_add_event_handler(&hci_callback);

    heartbeat_timer.process = &heartbeat_handler;
    btstack_run_loop_set_timer(&heartbeat_timer, 250);
    btstack_run_loop_add_timer(&heartbeat_timer);

    keyboard_timer.process = &keyboard_poll_handler;
    btstack_run_loop_set_timer(&keyboard_timer, 10);
    btstack_run_loop_add_timer(&keyboard_timer);

    hci_power_control(HCI_POWER_ON);
    return 0;
}