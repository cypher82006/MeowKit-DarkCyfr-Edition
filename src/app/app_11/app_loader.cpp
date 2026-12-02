/**
 * @file app_loader.cpp
 * @brief App11 — Dynamic SD App Loader (Lua 5.4 + WASM Wasm3 Engine)
 * @version 1.0
 */

#include "app_loader.h"
#include <SD_MMC.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <HTTPClient.h>
#include <WiFiUDP.h>
#include "../../bsp/config.h"
#include "../../bsp/i2c/I2C_Class.hpp"
#include "../../bsp/audio/ES7210_Class.hpp"
#include "../../system/settings_bridge.h"
#include <driver/i2s.h>
#include <esp_bt.h>
#include <esp_gap_ble_api.h>
#include "../../system/bluetooth_manager.h"
#include "../../system/usb_manager.h"
#include <esp_heap_caps.h>

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

#include "wasm3.h"
#include "m3_env.h"

namespace MOONCAKE::APPS
{
    static DEVICES* s_dev = nullptr;

    /* ── Cyber Palette ── */
    static constexpr uint16_t COL_BG     = 0x10A2;
    static constexpr uint16_t COL_PANEL  = 0x18E4;
    static constexpr uint16_t COL_BORDER = 0x31A6;
    static constexpr uint16_t COL_TEXT   = 0xFFFF;
    static constexpr uint16_t COL_MUTED  = 0x8410;
    static constexpr uint16_t COL_CYAN   = 0x07FF;
    static constexpr uint16_t COL_LIME   = 0xBEE7;
    static constexpr uint16_t COL_ORANGE = 0xFD20;
    static constexpr uint16_t COL_RED    = 0xF800;

    /* ══════════════════════════════════════════════════════════════════
     *  Lua Host Bindings (meow.*)
     * ══════════════════════════════════════════════════════════════════ */
    static int l_clear(lua_State* L) {
        uint16_t col = (uint16_t)luaL_optinteger(L, 1, COL_BG);
        if (s_dev) s_dev->Lcd.fillScreen(col);
        return 0;
    }

    static int l_text(lua_State* L) {
        if (!s_dev) return 0;
        int x = (int)std::round(luaL_checknumber(L, 1));
        int y = (int)std::round(luaL_checknumber(L, 2));
        const char* str = luaL_checkstring(L, 3);
        uint16_t col = (uint16_t)luaL_optinteger(L, 4, COL_TEXT);
        s_dev->Lcd.setFont(&fonts::efontCN_16);
        s_dev->Lcd.setTextColor(col);
        s_dev->Lcd.setCursor(x, y);
        s_dev->Lcd.print(str);
        return 0;
    }

    static int l_rect(lua_State* L) {
        if (!s_dev) return 0;
        int x = (int)std::round(luaL_checknumber(L, 1));
        int y = (int)std::round(luaL_checknumber(L, 2));
        int w = (int)std::round(luaL_checknumber(L, 3));
        int h = (int)std::round(luaL_checknumber(L, 4));
        uint16_t col = (uint16_t)luaL_optinteger(L, 5, COL_CYAN);
        bool fill = lua_toboolean(L, 6);
        if (fill) s_dev->Lcd.fillRect(x, y, w, h, col);
        else      s_dev->Lcd.drawRect(x, y, w, h, col);
        return 0;
    }

    static int l_circle(lua_State* L) {
        if (!s_dev) return 0;
        int x = (int)std::round(luaL_checknumber(L, 1));
        int y = (int)std::round(luaL_checknumber(L, 2));
        int r = (int)std::round(luaL_checknumber(L, 3));
        uint16_t col = (uint16_t)luaL_optinteger(L, 4, COL_CYAN);
        bool fill = lua_toboolean(L, 5);
        if (fill) s_dev->Lcd.fillCircle(x, y, r, col);
        else      s_dev->Lcd.drawCircle(x, y, r, col);
        return 0;
    }

    static int l_btn(lua_State* L) {
        bool pressed = false;
        if (lua_isinteger(L, 1)) {
            int b = (int)lua_tointeger(L, 1);
            switch (b) {
                case 0: pressed = (digitalRead(HAL_PIN_BTN_A) == LOW); break;
                case 1: pressed = (digitalRead(HAL_PIN_BTN_B) == LOW); break;
                case 2: pressed = (digitalRead(HAL_PIN_JOY_UP) == LOW); break;
                case 3: pressed = (digitalRead(HAL_PIN_JOY_DOWN) == LOW); break;
                case 4: pressed = (digitalRead(HAL_PIN_JOY_LEFT) == LOW); break;
                case 5: pressed = (digitalRead(HAL_PIN_JOY_RIGHT) == LOW); break;
                default: break;
            }
        } else if (lua_isstring(L, 1)) {
            const char* b = lua_tostring(L, 1);
            if (strcasecmp(b, "A") == 0)          pressed = (digitalRead(HAL_PIN_BTN_A) == LOW);
            else if (strcasecmp(b, "B") == 0)     pressed = (digitalRead(HAL_PIN_BTN_B) == LOW);
            else if (strcasecmp(b, "UP") == 0)    pressed = (digitalRead(HAL_PIN_JOY_UP) == LOW);
            else if (strcasecmp(b, "DOWN") == 0)  pressed = (digitalRead(HAL_PIN_JOY_DOWN) == LOW);
            else if (strcasecmp(b, "LEFT") == 0)  pressed = (digitalRead(HAL_PIN_JOY_LEFT) == LOW);
            else if (strcasecmp(b, "RIGHT") == 0) pressed = (digitalRead(HAL_PIN_JOY_RIGHT) == LOW);
        }
        lua_pushboolean(L, pressed);
        return 1;
    }

    static int l_imu(lua_State* L) {
        float ax = 0, ay = 0, az = 0;
        if (s_dev) s_dev->imu.getAccel(&ax, &ay, &az);
        lua_pushnumber(L, ax);
        lua_pushnumber(L, ay);
        lua_pushnumber(L, az);
        return 3;
    }

    static int l_gyro(lua_State* L) {
        float gx = 0, gy = 0, gz = 0;
        if (s_dev) s_dev->imu.getGyro(&gx, &gy, &gz);
        lua_pushnumber(L, gx);
        lua_pushnumber(L, gy);
        lua_pushnumber(L, gz);
        return 3;
    }

    static int l_mag(lua_State* L) {
        float mx = 0, my = 0, mz = 0;
        if (s_dev) s_dev->imu.getMag(&mx, &my, &mz);
        lua_pushnumber(L, mx);
        lua_pushnumber(L, my);
        lua_pushnumber(L, mz);
        return 3;
    }

    static int l_temp(lua_State* L) {
        float t = 0;
        if (s_dev) s_dev->imu.getTemp(&t);
        lua_pushnumber(L, t);
        return 1;
    }

    static int l_bat(lua_State* L) {
        float v = s_dev ? s_dev->pmu.getBatVoltage() : 0.0f;
        float pct = s_dev ? s_dev->pmu.getBatLevel() : 0.0f;
        bool charging = s_dev ? s_dev->pmu.isCharging() : false;
        bool vbus = s_dev ? s_dev->pmu.isVBUSExist() : false;
        lua_pushnumber(L, v);
        lua_pushnumber(L, pct);
        lua_pushboolean(L, charging);
        lua_pushboolean(L, vbus);
        return 4;
    }

    static int l_tone(lua_State* L) {
        if (!s_dev) return 0;
        int freq = (int)luaL_checkinteger(L, 1);
        int dur  = (int)luaL_checkinteger(L, 2);
        if (!s_dev->speaker.isEnabled()) s_dev->speaker.begin();
        s_dev->speaker.tone(freq, dur);
        return 0;
    }

    static int l_millis(lua_State* L) {
        lua_pushinteger(L, (lua_Integer)millis());
        return 1;
    }

    static int l_delay(lua_State* L) {
        int ms = (int)luaL_checkinteger(L, 1);
        delay(ms);
        return 0;
    }

    /* ── LED (WS2812B RGB) ── */
    static int l_led(lua_State* L) {
        if (!s_dev) return 0;
        int r = (int)luaL_optinteger(L, 1, 0);
        int g = (int)luaL_optinteger(L, 2, 0);
        int b = (int)luaL_optinteger(L, 3, 0);
        if (r <= 0 && g <= 0 && b <= 0) s_dev->led.off();
        else s_dev->led.setColor((uint8_t)constrain(r, 0, 255), (uint8_t)constrain(g, 0, 255), (uint8_t)constrain(b, 0, 255));
        return 0;
    }

    /* ── Capacitive Touch Panel ── */
    static int l_touch(lua_State* L) {
        if (!s_dev) { lua_pushboolean(L, false); lua_pushinteger(L, -1); lua_pushinteger(L, -1); return 3; }
        bool touched = s_dev->ctp.isTouched();
        int x = -1, y = -1;
        if (touched) s_dev->ctp.getPos(x, y);
        lua_pushboolean(L, touched);
        lua_pushinteger(L, x);
        lua_pushinteger(L, y);
        return 3;
    }

    /* ── WiFi & Network ── */
    static int l_wifi_connect(lua_State* L) {
        const char* ssid = luaL_checkstring(L, 1);
        const char* pass = luaL_optstring(L, 2, "");
        if (!s_dev) { lua_pushboolean(L, false); return 1; }
        s_dev->wifi.begin();
        bool ok = s_dev->wifi.connect(ssid, pass, 8000);
        lua_pushboolean(L, ok);
        return 1;
    }

    static int l_wifi_status(lua_State* L) {
        bool connected = (WiFi.status() == WL_CONNECTED);
        lua_newtable(L);
        lua_pushboolean(L, connected);
        lua_setfield(L, -2, "connected");
        lua_pushstring(L, connected ? WiFi.localIP().toString().c_str() : "0.0.0.0");
        lua_setfield(L, -2, "ip");
        lua_pushinteger(L, connected ? WiFi.RSSI() : 0);
        lua_setfield(L, -2, "rssi");
        lua_pushstring(L, WiFi.SSID().c_str());
        lua_setfield(L, -2, "ssid");
        return 1;
    }

    static int l_wifi_scan(lua_State* L) {
        if (digitalRead(HAL_PIN_BTN_B) == LOW) {
            lua_newtable(L);
            return 1;
        }
        WiFi.mode(WIFI_STA);
        WiFi.disconnect();
        delay(20);
        int n = WiFi.scanNetworks(false, true);
        lua_newtable(L);
        if (n > 0) {
            for (int i = 0; i < n; i++) {
                lua_newtable(L);
                lua_pushstring(L, WiFi.SSID(i).c_str());
                lua_setfield(L, -2, "ssid");
                lua_pushstring(L, WiFi.BSSIDstr(i).c_str());
                lua_setfield(L, -2, "bssid");
                lua_pushinteger(L, WiFi.RSSI(i));
                lua_setfield(L, -2, "rssi");
                lua_pushinteger(L, WiFi.channel(i));
                lua_setfield(L, -2, "channel");
                lua_pushboolean(L, WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
                lua_setfield(L, -2, "encrypted");
                lua_pushboolean(L, WiFi.SSID(i).length() == 0);
                lua_setfield(L, -2, "hidden");
                lua_rawseti(L, -2, i + 1);
            }
        }
        WiFi.scanDelete();
        return 1;
    }

    /* ── Tactical Wi-Fi Decloaker (Promiscuous 802.11 Sniffer + Directed Prober) ── */
    static char s_decloaked_ssid[33] = "";
    static uint8_t s_target_bssid[6] = {0};
    static volatile bool s_decloak_found = false;

    static void IRAM_ATTR s_promisc_decloak_cb(void* buf, wifi_promiscuous_pkt_type_t type) {
        if (type != WIFI_PKT_MGMT || s_decloak_found) return;
        const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
        const uint8_t* payload = pkt->payload;
        uint16_t len = pkt->rx_ctrl.sig_len;
        if (len < 24) return;

        uint8_t frame_ctrl = payload[0];
        uint8_t subtype = (frame_ctrl >> 4) & 0x0F;
        // Subtype 5 = Probe Response, 0 = Assoc Req, 2 = Reassoc Req
        if (subtype != 5 && subtype != 0 && subtype != 2) return;

        const uint8_t* bssid = &payload[16];
        if (memcmp(bssid, s_target_bssid, 6) != 0) return;

        size_t tag_offset = (subtype == 5) ? 36 : ((subtype == 0) ? 28 : 34);
        while (tag_offset + 2 <= len) {
            uint8_t tag_id = payload[tag_offset];
            uint8_t tag_len = payload[tag_offset + 1];
            if (tag_id == 0) { // SSID tag
                if (tag_len > 0 && tag_len <= 32) {
                    memcpy(s_decloaked_ssid, &payload[tag_offset + 2], tag_len);
                    s_decloaked_ssid[tag_len] = '\0';
                    s_decloak_found = true;
                }
                break;
            }
            tag_offset += 2 + tag_len;
        }
    }

    static int l_wifi_decloak(lua_State* L) {
        const char* bssid_str = luaL_checkstring(L, 1);
        int ch = (int)luaL_optinteger(L, 2, 1);
        int timeout_ms = (int)luaL_optinteger(L, 3, 1200);

        unsigned int b[6] = {0};
        if (sscanf(bssid_str, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
            lua_pushnil(L);
            lua_pushstring(L, "Invalid BSSID");
            return 2;
        }
        for (int i = 0; i < 6; i++) s_target_bssid[i] = (uint8_t)b[i];

        memset(s_decloaked_ssid, 0, sizeof(s_decloaked_ssid));
        s_decloak_found = false;

        WiFi.mode(WIFI_STA);
        WiFi.disconnect();
        esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        esp_wifi_set_promiscuous_rx_cb(&s_promisc_decloak_cb);
        esp_wifi_set_promiscuous(true);

        uint32_t start = millis();
        while ((millis() - start < (uint32_t)timeout_ms) && !s_decloak_found) {
            if (digitalRead(HAL_PIN_BTN_B) == LOW) break;
            delay(10);
        }

        esp_wifi_set_promiscuous(false);

        if (s_decloak_found && strlen(s_decloaked_ssid) > 0) {
            lua_pushstring(L, s_decloaked_ssid);
            return 1;
        }

        lua_pushnil(L);
        return 1;
    }

    static int l_http_get(lua_State* L) {
        const char* url = luaL_checkstring(L, 1);
        int timeout_ms = (int)luaL_optinteger(L, 2, 4000);
        HTTPClient http;
        http.setTimeout(timeout_ms);
        if (!http.begin(url)) {
            lua_pushnil(L);
            lua_pushstring(L, "Invalid URL");
            return 2;
        }
        int code = http.GET();
        if (code > 0) {
            String payload = http.getString();
            lua_pushinteger(L, code);
            lua_pushstring(L, payload.c_str());
            http.end();
            return 2;
        }
        http.end();
        lua_pushnil(L);
        lua_pushstring(L, "Connection Failed");
        return 2;
    }

    /* ── UDP for P2P / Walkie ── */
    static WiFiUDP s_udp;
    static bool s_udp_active = false;

    static int l_udp_bind(lua_State* L) {
        int port = (int)luaL_checkinteger(L, 1);
        if (s_udp_active) s_udp.stop();
        s_udp_active = (s_udp.begin((uint16_t)port) == 1);
        lua_pushboolean(L, s_udp_active);
        return 1;
    }

    static int l_udp_send(lua_State* L) {
        const char* ip = luaL_checkstring(L, 1);
        int port = (int)luaL_checkinteger(L, 2);
        const char* data = luaL_checkstring(L, 3);
        s_udp.beginPacket(ip, (uint16_t)port);
        s_udp.write((const uint8_t*)data, strlen(data));
        bool ok = (s_udp.endPacket() == 1);
        lua_pushboolean(L, ok);
        return 1;
    }

    static int l_udp_recv(lua_State* L) {
        int sz = s_udp.parsePacket();
        if (sz > 0) {
            std::vector<char> buf(sz + 1);
            int len = s_udp.read(buf.data(), sz);
            buf[len] = '\0';
            lua_pushstring(L, buf.data());
            lua_pushstring(L, s_udp.remoteIP().toString().c_str());
            lua_pushinteger(L, s_udp.remotePort());
            return 3;
        }
        return 0;
    }

    /* ── Hardware I2C Scanner ── */
    static int l_i2c_scan(lua_State* L) {
        bool res[128] = {false};
        In_I2C.scanID(res, 100000);
        lua_newtable(L);
        int count = 1;
        for (int i = 8; i < 120; i++) {
            if (res[i]) {
                char hex[10];
                snprintf(hex, sizeof(hex), "0x%02X", i);
                lua_pushstring(L, hex);
                lua_rawseti(L, -2, count++);
            }
        }
        return 1;
    }

    /* ── GPIO & ADC ── */
    static int l_pin_mode(lua_State* L) {
        int pin = (int)luaL_checkinteger(L, 1);
        const char* mode = luaL_optstring(L, 2, "in");
        if (strcasecmp(mode, "out") == 0) pinMode(pin, OUTPUT);
        else if (strcasecmp(mode, "pullup") == 0) pinMode(pin, INPUT_PULLUP);
        else pinMode(pin, INPUT);
        return 0;
    }

    static int l_pin_read(lua_State* L) {
        int pin = (int)luaL_checkinteger(L, 1);
        lua_pushinteger(L, digitalRead(pin));
        return 1;
    }

    static int l_pin_write(lua_State* L) {
        int pin = (int)luaL_checkinteger(L, 1);
        int val = (int)luaL_checkinteger(L, 2);
        digitalWrite(pin, val ? HIGH : LOW);
        return 0;
    }

    static int l_adc_read(lua_State* L) {
        int pin = (int)luaL_checkinteger(L, 1);
        lua_pushinteger(L, analogRead(pin));
        return 1;
    }

    /* ── File I/O ── */
    static int l_read_file(lua_State* L) {
        const char* path = luaL_checkstring(L, 1);
        File f = SD_MMC.open(path, FILE_READ);
        if (!f) return 0;
        size_t sz = f.size();
        std::vector<char> buf(sz + 1);
        f.read((uint8_t*)buf.data(), sz);
        buf[sz] = '\0';
        f.close();
        lua_pushstring(L, buf.data());
        return 1;
    }

    static int l_write_file(lua_State* L) {
        const char* path = luaL_checkstring(L, 1);
        const char* data = luaL_checkstring(L, 2);
        File f = SD_MMC.open(path, FILE_WRITE);
        if (!f) { lua_pushboolean(L, false); return 1; }
        f.write((const uint8_t*)data, strlen(data));
        f.close();
        lua_pushboolean(L, true);
        return 1;
    }

    static int l_append_file(lua_State* L) {
        const char* path = luaL_checkstring(L, 1);
        const char* data = luaL_checkstring(L, 2);
        File f = SD_MMC.open(path, FILE_APPEND);
        if (!f) { lua_pushboolean(L, false); return 1; }
        f.write((const uint8_t*)data, strlen(data));
        f.close();
        lua_pushboolean(L, true);
        return 1;
    }

    /* ── BLE AirTag / FindMy Beacon ── */
    static bool s_ble_airtag_active = false;
    static bluetooth_manager::Lease s_airtag_bt_lease = 0;
    static esp_ble_adv_params_t s_airtag_adv_params = {
        .adv_int_min        = 0x0100,
        .adv_int_max        = 0x0100,
        .adv_type           = ADV_TYPE_NONCONN_IND,
        .own_addr_type      = BLE_ADDR_TYPE_RANDOM,
        .peer_addr          = {0,0,0,0,0,0},
        .peer_addr_type     = BLE_ADDR_TYPE_PUBLIC,
        .channel_map        = ADV_CHNL_ALL,
        .adv_filter_policy  = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
    };

    static void _airtag_gap_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t* param) {
        (void)event; (void)param;
    }

    static void stop_ble_airtag() {
        if (s_ble_airtag_active && bluetooth_manager::owns(s_airtag_bt_lease)) {
            esp_ble_gap_stop_advertising();
        }
        s_ble_airtag_active = false;
        if (s_airtag_bt_lease) {
            bluetooth_manager::release(s_airtag_bt_lease);
            s_airtag_bt_lease = 0;
        }
    }

    /* ── High-Efficiency Memory & Driver Management ── */
    static void* lua_psram_alloc(void* ud, void* ptr, size_t osize, size_t nsize) {
        (void)ud; (void)osize;
        if (nsize == 0) {
            free(ptr);
            return nullptr;
        }
        if (psramFound()) {
            void* p = heap_caps_realloc(ptr, nsize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (p) return p;
        }
        return realloc(ptr, nsize);
    }

    static void stop_espnow();

    static void release_hardware_drivers() {
        if (s_udp_active) {
            s_udp.stop();
            s_udp_active = false;
        }
        stop_espnow();
        esp_wifi_set_promiscuous(false);
        stop_ble_airtag();
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        esp_wifi_stop();
        if (s_dev) {
            s_dev->led.off();
            s_dev->Lcd.setBrightness((uint8_t)(sys_get_brightness() * 255 / 100));
        }
    }

    static int l_mem(lua_State* L) {
        uint32_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        uint32_t int_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        uint32_t ps_free = psramFound() ? heap_caps_get_free_size(MALLOC_CAP_SPIRAM) : 0;
        lua_pushinteger(L, (lua_Integer)int_free);
        lua_pushinteger(L, (lua_Integer)int_largest);
        lua_pushinteger(L, (lua_Integer)ps_free);
        return 3;
    }

    static int l_gc(lua_State* L) {
        lua_gc(L, LUA_GCCOLLECT, 0);
        return 0;
    }

    static bool start_ble_airtag() {
        if (!s_ble_airtag_active) {
            if (!s_airtag_bt_lease) {
                s_airtag_bt_lease = bluetooth_manager::acquire(
                    bluetooth_manager::Owner::Other, "MeowKit",
                    _airtag_gap_cb, nullptr, nullptr);
            }
            if (!bluetooth_manager::owns(s_airtag_bt_lease)) {
                return false;
            }
            esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, ESP_PWR_LVL_P21);
            esp_ble_gap_start_advertising(&s_airtag_adv_params);
            s_ble_airtag_active = true;
        }
        if (!bluetooth_manager::owns(s_airtag_bt_lease)) {
            s_ble_airtag_active = false;
            return false;
        }

        uint8_t pkt[32];
        uint8_t i = 0;
        pkt[i++] = 0x1E;
        pkt[i++] = 0xFF;
        pkt[i++] = 0x4C;
        pkt[i++] = 0x00;
        pkt[i++] = 0x12;
        pkt[i++] = 0x19;
        pkt[i++] = 0x10;
        for (int k = 0; k < 22; k++) {
            pkt[i++] = (uint8_t)(esp_random() & 0xFF);
        }
        pkt[i++] = 0x00;
        pkt[i++] = 0xEC;

        esp_bd_addr_t rand_addr;
        for (int k = 0; k < 6; k++) rand_addr[k] = (uint8_t)(esp_random() & 0xFF);
        rand_addr[0] |= 0xC0;
        esp_ble_gap_set_rand_addr(rand_addr);
        esp_ble_gap_config_adv_data_raw(pkt, i);
        return true;
    }

    static int l_ble_airtag(lua_State* L) {
        bool enable = lua_toboolean(L, 1);
        if (enable) {
            lua_pushboolean(L, start_ble_airtag());
        } else {
            stop_ble_airtag();
            lua_pushboolean(L, false);
        }
        return 1;
    }

    /* ── Audio Recorder / Wiretap ── */
    static int l_record_wav(lua_State* L) {
        const char* path = luaL_checkstring(L, 1);
        int seconds = (int)luaL_optinteger(L, 2, 5);
        if (seconds <= 0) seconds = 1;
        if (seconds > 120) seconds = 120;

        ES7210_Class es7210(ES7210_I2C_ADDR, &In_I2C);
        bool codec_ok = es7210.begin(16000, ES7210_BIT_16, ES7210_FMT_I2S, ES7210_SIGNAL_I2S);
        if (!codec_ok) {
            lua_pushboolean(L, false);
            lua_pushstring(L, "ES7210 init failed");
            return 2;
        }
        es7210.selectMic(ES7210_MIC1 | ES7210_MIC2);
        es7210.setGain(ES7210_GAIN_30DB);
        es7210.start();

        i2s_config_t i2s_cfg = {};
        i2s_cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
        i2s_cfg.sample_rate = 16000;
        i2s_cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
        i2s_cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
        i2s_cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
        i2s_cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
        i2s_cfg.dma_buf_count = 4;
        i2s_cfg.dma_buf_len = 512;
        i2s_cfg.use_apll = false;

        esp_err_t err = i2s_driver_install(I2S_NUM_1, &i2s_cfg, 0, nullptr);
        if (err != ESP_OK) {
            es7210.stop();
            es7210.end();
            lua_pushboolean(L, false);
            lua_pushstring(L, "I2S install failed");
            return 2;
        }

        i2s_pin_config_t pins = {};
        pins.mck_io_num   = HAL_PIN_I2S_MCLK;
        pins.bck_io_num   = HAL_PIN_I2S_BCLK;
        pins.ws_io_num    = HAL_PIN_I2S_WS;
        pins.data_out_num = I2S_PIN_NO_CHANGE;
        pins.data_in_num  = HAL_PIN_I2S_DIN;
        i2s_set_pin(I2S_NUM_1, &pins);
        i2s_zero_dma_buffer(I2S_NUM_1);
        i2s_start(I2S_NUM_1);

        const char* lastSlash = strrchr(path, '/');
        if (lastSlash && lastSlash != path) {
            std::string parentDir(path, lastSlash - path);
            if (!SD_MMC.exists(parentDir.c_str())) {
                SD_MMC.mkdir(parentDir.c_str());
            }
        }

        File f = SD_MMC.open(path, FILE_WRITE);
        if (!f) {
            i2s_stop(I2S_NUM_1);
            i2s_driver_uninstall(I2S_NUM_1);
            es7210.stop();
            es7210.end();
            lua_pushboolean(L, false);
            lua_pushstring(L, "Failed to create SD file");
            return 2;
        }

        uint32_t sampleRate = 16000;
        uint16_t numChannels = 1;
        uint16_t bitsPerSample = 16;
        uint32_t byteRate = sampleRate * numChannels * (bitsPerSample / 8);
        uint16_t blockAlign = numChannels * (bitsPerSample / 8);
        uint32_t totalSamples = sampleRate * seconds;
        uint32_t subChunk2Size = totalSamples * (bitsPerSample / 8);
        uint32_t chunkSize = 36 + subChunk2Size;

        uint8_t wav_hdr[44];
        memcpy(&wav_hdr[0], "RIFF", 4);
        memcpy(&wav_hdr[4], &chunkSize, 4);
        memcpy(&wav_hdr[8], "WAVE", 4);
        memcpy(&wav_hdr[12], "fmt ", 4);
        uint32_t subChunk1Size = 16;
        memcpy(&wav_hdr[16], &subChunk1Size, 4);
        uint16_t audioFormat = 1;
        memcpy(&wav_hdr[20], &audioFormat, 2);
        memcpy(&wav_hdr[22], &numChannels, 2);
        memcpy(&wav_hdr[24], &sampleRate, 4);
        memcpy(&wav_hdr[28], &byteRate, 4);
        memcpy(&wav_hdr[32], &blockAlign, 2);
        memcpy(&wav_hdr[34], &bitsPerSample, 2);
        memcpy(&wav_hdr[36], "data", 4);
        memcpy(&wav_hdr[40], &subChunk2Size, 4);

        f.write(wav_hdr, 44);

        constexpr size_t kChunk = 512;
        int16_t stereo_buf[kChunk * 2];
        int16_t mono_buf[kChunk];

        uint32_t samplesWritten = 0;
        while (samplesWritten < totalSamples) {
            if (digitalRead(HAL_PIN_BTN_B) == LOW) {
                break;
            }

            size_t toRead = std::min((uint32_t)kChunk, totalSamples - samplesWritten);
            size_t bytesRead = 0;
            i2s_read(I2S_NUM_1, stereo_buf, toRead * 2 * sizeof(int16_t), &bytesRead, pdMS_TO_TICKS(100));

            size_t samples = bytesRead / (2 * sizeof(int16_t));
            for (size_t k = 0; k < samples; k++) {
                mono_buf[k] = stereo_buf[k * 2];
            }
            if (samples > 0) {
                f.write((const uint8_t*)mono_buf, samples * sizeof(int16_t));
                samplesWritten += samples;
            }
        }

        if (samplesWritten != totalSamples) {
            subChunk2Size = samplesWritten * (bitsPerSample / 8);
            chunkSize = 36 + subChunk2Size;
            f.seek(4);
            f.write((const uint8_t*)&chunkSize, 4);
            f.seek(40);
            f.write((const uint8_t*)&subChunk2Size, 4);
        }

        f.flush();
        f.close();

        i2s_stop(I2S_NUM_1);
        i2s_driver_uninstall(I2S_NUM_1);
        es7210.stop();
        es7210.end();

        lua_pushboolean(L, true);
        lua_pushinteger(L, (lua_Integer)samplesWritten);
        return 2;
    }

    static int l_mic_level(lua_State* L) {
        ES7210_Class es7210(ES7210_I2C_ADDR, &In_I2C);
        if (!es7210.begin(16000, ES7210_BIT_16, ES7210_FMT_I2S, ES7210_SIGNAL_I2S)) {
            lua_pushinteger(L, 0);
            return 1;
        }
        es7210.selectMic(ES7210_MIC1 | ES7210_MIC2);
        es7210.setGain(ES7210_GAIN_30DB);
        es7210.start();

        i2s_config_t i2s_cfg = {};
        i2s_cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
        i2s_cfg.sample_rate = 16000;
        i2s_cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
        i2s_cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
        i2s_cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
        i2s_cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
        i2s_cfg.dma_buf_count = 2;
        i2s_cfg.dma_buf_len = 256;
        i2s_cfg.use_apll = false;

        int level = 0;
        if (i2s_driver_install(I2S_NUM_1, &i2s_cfg, 0, nullptr) == ESP_OK) {
            i2s_pin_config_t pins = {};
            pins.mck_io_num   = HAL_PIN_I2S_MCLK;
            pins.bck_io_num   = HAL_PIN_I2S_BCLK;
            pins.ws_io_num    = HAL_PIN_I2S_WS;
            pins.data_out_num = I2S_PIN_NO_CHANGE;
            pins.data_in_num  = HAL_PIN_I2S_DIN;
            i2s_set_pin(I2S_NUM_1, &pins);
            i2s_zero_dma_buffer(I2S_NUM_1);
            i2s_start(I2S_NUM_1);

            int16_t sbuf[256];
            size_t bread = 0;
            i2s_read(I2S_NUM_1, sbuf, sizeof(sbuf), &bread, pdMS_TO_TICKS(50));

            int32_t max_val = 0;
            size_t samples = bread / sizeof(int16_t);
            for (size_t i = 0; i < samples; i++) {
                int32_t v = std::abs((int32_t)sbuf[i]);
                if (v > max_val) max_val = v;
            }

            i2s_stop(I2S_NUM_1);
            i2s_driver_uninstall(I2S_NUM_1);
            level = (max_val * 100) / 32767;
        }

        es7210.stop();
        es7210.end();
        lua_pushinteger(L, constrain(level, 0, 100));
        return 1;
    }

    /* ── Backlight Control (Pocket / Stealth Screen-Off Mode) ── */
    static int l_backlight(lua_State* L) {
        if (!s_dev) return 0;
        if (lua_isnoneornil(L, 1)) {
            s_dev->Lcd.setBrightness((uint8_t)(sys_get_brightness() * 255 / 100));
        } else {
            int lvl = constrain((int)luaL_checkinteger(L, 1), 0, 255);
            s_dev->Lcd.setBrightness((uint8_t)lvl);
        }
        return 0;
    }

    static void bytes_to_hex(const uint8_t* src, size_t len, char* dst, size_t dst_sz) {
        static const char hex[] = "0123456789ABCDEF";
        size_t o = 0;
        for (size_t i = 0; i < len && o + 2 < dst_sz; i++) {
            dst[o++] = hex[src[i] >> 4];
            dst[o++] = hex[src[i] & 0x0F];
        }
        dst[o] = '\0';
    }

    /* ── Passive/Active BLE Surveillance & Tracker Scanner ── */
    struct BleScanEntry {
        uint8_t  bda[6];
        char     name[32];
        int8_t   rssi;
        uint16_t company_id;
        bool     has_company;
        uint8_t  mfg_data[32];
        uint8_t  mfg_len;
        uint16_t uuids[8];
        uint8_t  uuid_cnt;
        uint8_t  svc_data[32];
        uint8_t  svc_len;
    };

    static constexpr size_t MAX_BLE_SCAN = 48;
    static BleScanEntry* s_ble_results = nullptr;
    static size_t s_ble_result_cnt = 0;
    static volatile bool s_ble_scan_started = false;
    static volatile bool s_ble_scan_done = false;
    static uint32_t s_ble_scan_secs = 2;
    static portMUX_TYPE s_ble_mux = portMUX_INITIALIZER_UNLOCKED;

    static esp_ble_scan_params_t s_ble_scan_params = {
        .scan_type              = BLE_SCAN_TYPE_ACTIVE,
        .own_addr_type          = BLE_ADDR_TYPE_PUBLIC,
        .scan_filter_policy     = BLE_SCAN_FILTER_ALLOW_ALL,
        .scan_interval          = 0x50,
        .scan_window            = 0x30,
        .scan_duplicate         = BLE_SCAN_DUPLICATE_DISABLE
    };

    static void _ble_add_uuid(BleScanEntry& e, uint16_t u) {
        for (uint8_t i = 0; i < e.uuid_cnt; i++) {
            if (e.uuids[i] == u) return;
        }
        if (e.uuid_cnt < 8) e.uuids[e.uuid_cnt++] = u;
    }

    static void _ble_parse_ad(BleScanEntry& e, const uint8_t* ad, size_t len) {
        size_t pos = 0;
        while (pos + 1 < len) {
            uint8_t flen = ad[pos];
            if (flen == 0 || pos + 1 + flen > len) break;
            uint8_t ftype = ad[pos + 1];
            const uint8_t* fdata = &ad[pos + 2];
            size_t dlen = flen - 1;

            if ((ftype == 0x08 || ftype == 0x09) && dlen > 0 && e.name[0] == '\0') {
                size_t n = (dlen < 31) ? dlen : 31;
                memcpy(e.name, fdata, n);
                e.name[n] = '\0';
            } else if (ftype == 0xFF && dlen >= 2) {
                e.company_id = (uint16_t)fdata[0] | ((uint16_t)fdata[1] << 8);
                e.has_company = true;
                size_t n = (dlen < 32) ? dlen : 32;
                memcpy(e.mfg_data, fdata, n);
                e.mfg_len = (uint8_t)n;
            } else if ((ftype == 0x02 || ftype == 0x03) && dlen >= 2) {
                for (size_t i = 0; i + 1 < dlen; i += 2) {
                    _ble_add_uuid(e, (uint16_t)fdata[i] | ((uint16_t)fdata[i + 1] << 8));
                }
            } else if (ftype == 0x16 && dlen >= 2) {
                uint16_t u = (uint16_t)fdata[0] | ((uint16_t)fdata[1] << 8);
                _ble_add_uuid(e, u);
                // Prioritize ASTM F3411 Remote ID (0xFFFA) or first non-empty service data
                if (e.svc_len == 0 || u == 0xFFFA) {
                    size_t n = (dlen < 32) ? dlen : 32;
                    memcpy(e.svc_data, fdata, n);
                    e.svc_len = (uint8_t)n;
                }
            }
            pos += 1 + flen;
        }
    }

    static void _ble_scan_gap_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t* param) {
        if (event == ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT) {
            esp_ble_gap_start_scanning(s_ble_scan_secs);
            s_ble_scan_started = true;
        } else if (event == ESP_GAP_BLE_SCAN_RESULT_EVT) {
            auto& r = param->scan_rst;
            if (r.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
                portENTER_CRITICAL(&s_ble_mux);
                if (s_ble_results) {
                    int idx = -1;
                    for (size_t i = 0; i < s_ble_result_cnt; i++) {
                        if (memcmp(s_ble_results[i].bda, r.bda, 6) == 0) {
                            idx = (int)i;
                            break;
                        }
                    }
                    if (idx < 0 && s_ble_result_cnt < MAX_BLE_SCAN) {
                        idx = (int)s_ble_result_cnt++;
                        memset(&s_ble_results[idx], 0, sizeof(BleScanEntry));
                        memcpy(s_ble_results[idx].bda, r.bda, 6);
                    }
                    if (idx >= 0) {
                        BleScanEntry& e = s_ble_results[idx];
                        e.rssi = (int8_t)r.rssi;
                        if (r.adv_data_len > 0) _ble_parse_ad(e, r.ble_adv, r.adv_data_len);
                        if (r.scan_rsp_len > 0) _ble_parse_ad(e, r.ble_adv + r.adv_data_len, r.scan_rsp_len);
                    }
                }
                portEXIT_CRITICAL(&s_ble_mux);
            } else if (r.search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) {
                s_ble_scan_done = true;
            }
        }
    }

    static int l_ble_scan(lua_State* L) {
        int dur_ms = constrain((int)luaL_optinteger(L, 1, 1500), 300, 4000);
        if (digitalRead(HAL_PIN_BTN_B) == LOW) {
            lua_newtable(L);
            return 1;
        }

        // Release AirTag beacon if active so we can cleanly acquire BLE lease
        stop_ble_airtag();

        BleScanEntry* scan_buf = (BleScanEntry*)(psramFound()
            ? ps_calloc(MAX_BLE_SCAN, sizeof(BleScanEntry))
            : calloc(MAX_BLE_SCAN, sizeof(BleScanEntry)));
        if (!scan_buf) {
            lua_pushnil(L);
            lua_pushstring(L, "OOM: BLE scan buffer");
            return 2;
        }

        portENTER_CRITICAL(&s_ble_mux);
        s_ble_results = scan_buf;
        s_ble_result_cnt = 0;
        portEXIT_CRITICAL(&s_ble_mux);
        s_ble_scan_started = false;
        s_ble_scan_done = false;
        s_ble_scan_secs = (uint32_t)((dur_ms + 999) / 1000);

        bluetooth_manager::Lease lease = bluetooth_manager::acquire(
            bluetooth_manager::Owner::Other, "MeowScan",
            _ble_scan_gap_cb, nullptr, nullptr);
        if (!bluetooth_manager::owns(lease)) {
            portENTER_CRITICAL(&s_ble_mux);
            s_ble_results = nullptr;
            s_ble_result_cnt = 0;
            portEXIT_CRITICAL(&s_ble_mux);
            free(scan_buf);
            lua_pushnil(L);
            lua_pushstring(L, bluetooth_manager::enabled() ? "BT busy/fault" : "Enable BT in Settings");
            return 2;
        }

        esp_ble_gap_set_scan_params(&s_ble_scan_params);
        uint32_t start = millis();
        while ((millis() - start < (uint32_t)dur_ms) && !s_ble_scan_done) {
            usb_manager_poll();
            if (digitalRead(HAL_PIN_BTN_B) == LOW) break;
            delay(15);
        }

        esp_ble_gap_stop_scanning();
        bluetooth_manager::release(lease);

        lua_newtable(L);
        char mac_str[18];
        char hex_buf[68];
        for (size_t i = 0; i < s_ble_result_cnt; i++) {
            const BleScanEntry& e = scan_buf[i];
            lua_newtable(L);

            snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                e.bda[0], e.bda[1], e.bda[2], e.bda[3], e.bda[4], e.bda[5]);
            lua_pushstring(L, mac_str);       lua_setfield(L, -2, "mac");
            lua_pushstring(L, e.name);        lua_setfield(L, -2, "name");
            lua_pushinteger(L, e.rssi);       lua_setfield(L, -2, "rssi");
            if (e.has_company) {
                lua_pushinteger(L, e.company_id);
                lua_setfield(L, -2, "company_id");
            }
            bytes_to_hex(e.mfg_data, e.mfg_len, hex_buf, sizeof(hex_buf));
            lua_pushstring(L, hex_buf);       lua_setfield(L, -2, "mfg_hex");

            bytes_to_hex(e.svc_data, e.svc_len, hex_buf, sizeof(hex_buf));
            lua_pushstring(L, hex_buf);       lua_setfield(L, -2, "service_data_hex");

            lua_newtable(L);
            for (uint8_t u = 0; u < e.uuid_cnt; u++) {
                char ustr[6];
                snprintf(ustr, sizeof(ustr), "%04X", e.uuids[u]);
                lua_pushstring(L, ustr);
                lua_rawseti(L, -2, u + 1);
            }
            lua_setfield(L, -2, "uuids");

            lua_rawseti(L, -2, (lua_Integer)(i + 1));
        }

        portENTER_CRITICAL(&s_ble_mux);
        s_ble_results = nullptr;
        s_ble_result_cnt = 0;
        portEXIT_CRITICAL(&s_ble_mux);
        free(scan_buf);
        return 1;
    }

    /* ── 802.11 Management-Frame Sniffer (Deauth, Pwnagotchi, Remote ID, Fox Hunt) ── */
    struct SniffSeen {
        uint8_t mac[6];
        int8_t  rssi;
        uint8_t ch;
        char    ssid[33];
    };
    struct SniffRemoteId {
        uint8_t mac[6];
        int8_t  rssi;
        uint8_t data[32];
        uint8_t len;
    };

    static constexpr size_t MAX_SNIFF_SEEN = 24;
    static constexpr size_t MAX_SNIFF_RID  = 4;
    static portMUX_TYPE s_sniff_mux = portMUX_INITIALIZER_UNLOCKED;
    static uint32_t s_sniff_mgmt_total = 0;
    static uint32_t s_sniff_deauth_cnt = 0;
    static uint32_t s_sniff_bcast_deauth = 0;
    static uint8_t  s_sniff_top_deauth_mac[6] = {0};
    static uint32_t s_sniff_ch_counts[14] = {0};
    static bool     s_sniff_pwnagotchi = false;
    static SniffSeen s_sniff_seen[MAX_SNIFF_SEEN];
    static size_t    s_sniff_seen_cnt = 0;
    static SniffRemoteId s_sniff_rid[MAX_SNIFF_RID];
    static size_t    s_sniff_rid_cnt = 0;

    static void IRAM_ATTR _wifi_sniff_cb(void* buf, wifi_promiscuous_pkt_type_t type) {
        if (type != WIFI_PKT_MGMT) return;
        const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
        const uint8_t* p = pkt->payload;
        uint16_t len = pkt->rx_ctrl.sig_len;
        if (len < 24) return;

        uint8_t subtype = (p[0] >> 4) & 0x0F;
        uint8_t ch = pkt->rx_ctrl.channel;
        int8_t rssi = (int8_t)pkt->rx_ctrl.rssi;
        const uint8_t* da = &p[4];
        const uint8_t* sa = &p[10];

        portENTER_CRITICAL_ISR(&s_sniff_mux);
        s_sniff_mgmt_total++;
        if (ch >= 1 && ch <= 13) s_sniff_ch_counts[ch]++;

        // Deauth (0x0C) or Disassoc (0x0A)
        if (subtype == 0x0C || subtype == 0x0A) {
            s_sniff_deauth_cnt++;
            memcpy(s_sniff_top_deauth_mac, sa, 6);
            if (da[0] == 0xFF && da[1] == 0xFF && da[2] == 0xFF &&
                da[3] == 0xFF && da[4] == 0xFF && da[5] == 0xFF) {
                s_sniff_bcast_deauth++;
            }
        }

        // Pwnagotchi classic BSSID/SA check (DE:AD:BE:EF:DE:AD)
        if (sa[0] == 0xDE && sa[1] == 0xAD && sa[2] == 0xBE &&
            sa[3] == 0xEF && sa[4] == 0xDE && sa[5] == 0xAD) {
            s_sniff_pwnagotchi = true;
        }

        // Track up to MAX_SNIFF_SEEN transmitters for Fox Hunt & Beacon IE parsing
        int sidx = -1;
        for (size_t i = 0; i < s_sniff_seen_cnt; i++) {
            if (memcmp(s_sniff_seen[i].mac, sa, 6) == 0) { sidx = (int)i; break; }
        }
        if (sidx < 0 && s_sniff_seen_cnt < MAX_SNIFF_SEEN) {
            sidx = (int)s_sniff_seen_cnt++;
            memset(&s_sniff_seen[sidx], 0, sizeof(SniffSeen));
            memcpy(s_sniff_seen[sidx].mac, sa, 6);
        }
        if (sidx >= 0) {
            s_sniff_seen[sidx].rssi = rssi;
            s_sniff_seen[sidx].ch = ch;
        }

        // Parse Beacon (0x08) / Probe Resp (0x05) IEs for SSID & ASTM F3411 Remote ID
        if ((subtype == 0x08 || subtype == 0x05) && len > 38) {
            size_t off = 36;
            while (off + 2 <= len) {
                uint8_t id = p[off];
                uint8_t ilen = p[off + 1];
                if (off + 2 + ilen > len) break;
                if (id == 0 && ilen > 0 && ilen <= 32 && sidx >= 0 && s_sniff_seen[sidx].ssid[0] == '\0') {
                    memcpy(s_sniff_seen[sidx].ssid, &p[off + 2], ilen);
                    s_sniff_seen[sidx].ssid[ilen] = '\0';
                } else if (id == 0xDD && ilen >= 5) {
                    // ASTM F3411 Open Drone ID: OUI FA:0B:BC + Type 0x0D
                    if (p[off + 2] == 0xFA && p[off + 3] == 0x0B &&
                        p[off + 4] == 0xBC && p[off + 5] == 0x0D &&
                        s_sniff_rid_cnt < MAX_SNIFF_RID) {
                        bool dup = false;
                        for (size_t k = 0; k < s_sniff_rid_cnt; k++) {
                            if (memcmp(s_sniff_rid[k].mac, sa, 6) == 0) { dup = true; break; }
                        }
                        if (!dup) {
                            SniffRemoteId& r = s_sniff_rid[s_sniff_rid_cnt++];
                            memcpy(r.mac, sa, 6);
                            r.rssi = rssi;
                            size_t copy_n = (ilen - 4 < 32) ? (ilen - 4) : 32;
                            memcpy(r.data, &p[off + 6], copy_n);
                            r.len = (uint8_t)copy_n;
                        }
                    }
                }
                off += 2 + ilen;
            }
        }
        portEXIT_CRITICAL_ISR(&s_sniff_mux);
    }

    static int l_wifi_sniff(lua_State* L) {
        int dur_ms = constrain((int)luaL_optinteger(L, 1, 1300), 200, 4000);
        int lock_ch = (int)luaL_optinteger(L, 2, 0);

        portENTER_CRITICAL(&s_sniff_mux);
        s_sniff_mgmt_total = 0;
        s_sniff_deauth_cnt = 0;
        s_sniff_bcast_deauth = 0;
        memset(s_sniff_top_deauth_mac, 0, 6);
        memset(s_sniff_ch_counts, 0, sizeof(s_sniff_ch_counts));
        s_sniff_pwnagotchi = false;
        s_sniff_seen_cnt = 0;
        s_sniff_rid_cnt = 0;
        portEXIT_CRITICAL(&s_sniff_mux);

        WiFi.mode(WIFI_STA);
        WiFi.disconnect();
        wifi_promiscuous_filter_t filt = { .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT };
        esp_wifi_set_promiscuous_filter(&filt);
        esp_wifi_set_promiscuous_rx_cb(&_wifi_sniff_cb);
        esp_wifi_set_promiscuous(true);

        if (lock_ch >= 1 && lock_ch <= 13) {
            esp_wifi_set_channel((uint8_t)lock_ch, WIFI_SECOND_CHAN_NONE);
            uint32_t start = millis();
            while (millis() - start < (uint32_t)dur_ms) {
                if (digitalRead(HAL_PIN_BTN_B) == LOW) break;
                delay(10);
            }
        } else {
            uint32_t per_ch = (uint32_t)dur_ms / 13u;
            if (per_ch < 25) per_ch = 25;
            for (uint8_t ch = 1; ch <= 13; ch++) {
                if (digitalRead(HAL_PIN_BTN_B) == LOW) break;
                esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
                uint32_t t0 = millis();
                while (millis() - t0 < per_ch) {
                    if (digitalRead(HAL_PIN_BTN_B) == LOW) break;
                    delay(10);
                }
            }
        }

        esp_wifi_set_promiscuous(false);

        char mac_str[18];
        char hex_buf[68];
        lua_newtable(L);
        lua_pushinteger(L, s_sniff_mgmt_total);   lua_setfield(L, -2, "mgmt_total");
        lua_pushinteger(L, s_sniff_deauth_cnt);   lua_setfield(L, -2, "deauth_count");
        lua_pushinteger(L, s_sniff_bcast_deauth); lua_setfield(L, -2, "bcast_deauth");
        lua_pushboolean(L, s_sniff_pwnagotchi);   lua_setfield(L, -2, "pwnagotchi");
        snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
            s_sniff_top_deauth_mac[0], s_sniff_top_deauth_mac[1], s_sniff_top_deauth_mac[2],
            s_sniff_top_deauth_mac[3], s_sniff_top_deauth_mac[4], s_sniff_top_deauth_mac[5]);
        lua_pushstring(L, mac_str);               lua_setfield(L, -2, "top_deauth_mac");

        // ch_counts[1..13]
        lua_newtable(L);
        for (int ch = 1; ch <= 13; ch++) {
            lua_pushinteger(L, s_sniff_ch_counts[ch]);
            lua_rawseti(L, -2, ch);
        }
        lua_setfield(L, -2, "ch_counts");

        // seen transmitters
        lua_newtable(L);
        for (size_t i = 0; i < s_sniff_seen_cnt; i++) {
            const SniffSeen& s = s_sniff_seen[i];
            lua_newtable(L);
            snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                s.mac[0], s.mac[1], s.mac[2], s.mac[3], s.mac[4], s.mac[5]);
            lua_pushstring(L, mac_str); lua_setfield(L, -2, "mac");
            lua_pushinteger(L, s.rssi); lua_setfield(L, -2, "rssi");
            lua_pushinteger(L, s.ch);   lua_setfield(L, -2, "ch");
            lua_pushstring(L, s.ssid);  lua_setfield(L, -2, "ssid");
            lua_rawseti(L, -2, (lua_Integer)(i + 1));
        }
        lua_setfield(L, -2, "seen");

        // Wi-Fi Remote ID frames
        lua_newtable(L);
        for (size_t i = 0; i < s_sniff_rid_cnt; i++) {
            const SniffRemoteId& r = s_sniff_rid[i];
            lua_newtable(L);
            snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                r.mac[0], r.mac[1], r.mac[2], r.mac[3], r.mac[4], r.mac[5]);
            lua_pushstring(L, mac_str); lua_setfield(L, -2, "mac");
            lua_pushinteger(L, r.rssi); lua_setfield(L, -2, "rssi");
            bytes_to_hex(r.data, r.len, hex_buf, sizeof(hex_buf));
            lua_pushstring(L, hex_buf); lua_setfield(L, -2, "hex");
            lua_rawseti(L, -2, (lua_Integer)(i + 1));
        }
        lua_setfield(L, -2, "remote_id");
        return 1;
    }

    /* ── Off-Grid ESP-NOW Squad Mesh ── */
    struct EspNowMsg {
        uint8_t mac[6];
        char    data[241];
        uint8_t len;
    };
    static constexpr size_t ESPNOW_Q_CAP = 16;
    static EspNowMsg* s_espnow_q = nullptr;
    static volatile size_t s_espnow_head = 0;
    static volatile size_t s_espnow_tail = 0;
    static bool s_espnow_active = false;
    static uint8_t s_espnow_ch = 1;
    static portMUX_TYPE s_espnow_mux = portMUX_INITIALIZER_UNLOCKED;

    static void _espnow_rx_cb(const uint8_t* mac, const uint8_t* data, int len) {
        if (!mac || !data || len <= 0) return;
        portENTER_CRITICAL_ISR(&s_espnow_mux);
        if (s_espnow_q) {
            size_t next = (s_espnow_head + 1) % ESPNOW_Q_CAP;
            if (next != s_espnow_tail) {
                EspNowMsg& m = s_espnow_q[s_espnow_head];
                memcpy(m.mac, mac, 6);
                size_t n = (len > 240) ? 240 : (size_t)len;
                memcpy(m.data, data, n);
                m.data[n] = '\0';
                m.len = (uint8_t)n;
                s_espnow_head = next;
            }
        }
        portEXIT_CRITICAL_ISR(&s_espnow_mux);
    }

    static void stop_espnow() {
        if (s_espnow_active) {
            esp_now_deinit();
            s_espnow_active = false;
        }
        EspNowMsg* q = nullptr;
        portENTER_CRITICAL(&s_espnow_mux);
        q = s_espnow_q;
        s_espnow_q = nullptr;
        s_espnow_head = s_espnow_tail = 0;
        portEXIT_CRITICAL(&s_espnow_mux);
        if (q) free(q);
    }

    static int l_espnow_init(lua_State* L) {
        int ch = constrain((int)luaL_optinteger(L, 1, 1), 1, 13);
        stop_espnow();
        EspNowMsg* q = (EspNowMsg*)calloc(ESPNOW_Q_CAP, sizeof(EspNowMsg));
        if (!q) {
            lua_pushboolean(L, false);
            return 1;
        }
        portENTER_CRITICAL(&s_espnow_mux);
        s_espnow_q = q;
        s_espnow_head = s_espnow_tail = 0;
        portEXIT_CRITICAL(&s_espnow_mux);

        WiFi.mode(WIFI_STA);
        WiFi.disconnect();
        esp_wifi_set_channel((uint8_t)ch, WIFI_SECOND_CHAN_NONE);
        if (esp_now_init() != ESP_OK) {
            stop_espnow();
            lua_pushboolean(L, false);
            return 1;
        }
        esp_now_register_recv_cb(_espnow_rx_cb);
        esp_now_peer_info_t bcast = {};
        memset(bcast.peer_addr, 0xFF, 6);
        bcast.channel = (uint8_t)ch;
        bcast.encrypt = false;
        esp_now_add_peer(&bcast);
        s_espnow_ch = (uint8_t)ch;
        s_espnow_active = true;
        lua_pushboolean(L, true);
        return 1;
    }

    static int l_espnow_send(lua_State* L) {
        if (!s_espnow_active) { lua_pushboolean(L, false); return 1; }
        size_t dlen = 0;
        const char* payload = luaL_checklstring(L, 1, &dlen);
        if (dlen > 240) dlen = 240;

        uint8_t peer[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        if (lua_isstring(L, 2)) {
            const char* mstr = lua_tostring(L, 2);
            unsigned int b[6] = {0};
            if (sscanf(mstr, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6) {
                for (int i = 0; i < 6; i++) peer[i] = (uint8_t)b[i];
                if (!esp_now_is_peer_exist(peer)) {
                    esp_now_peer_info_t p = {};
                    memcpy(p.peer_addr, peer, 6);
                    p.channel = s_espnow_ch;
                    p.encrypt = false;
                    esp_now_add_peer(&p);
                }
            }
        }
        esp_err_t rc = esp_now_send(peer, (const uint8_t*)payload, dlen);
        lua_pushboolean(L, rc == ESP_OK);
        return 1;
    }

    static int l_espnow_recv(lua_State* L) {
        if (!s_espnow_active) return 0;
        EspNowMsg msg;
        bool has = false;
        portENTER_CRITICAL(&s_espnow_mux);
        if (s_espnow_q && s_espnow_tail != s_espnow_head) {
            msg = s_espnow_q[s_espnow_tail];
            s_espnow_tail = (s_espnow_tail + 1) % ESPNOW_Q_CAP;
            has = true;
        }
        portEXIT_CRITICAL(&s_espnow_mux);
        if (!has) return 0;

        char mac_str[18];
        snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
            msg.mac[0], msg.mac[1], msg.mac[2], msg.mac[3], msg.mac[4], msg.mac[5]);
        lua_pushlstring(L, msg.data, msg.len);
        lua_pushstring(L, mac_str);
        return 2;
    }

    static int l_espnow_stop(lua_State* L) {
        stop_espnow();
        return 0;
    }

    static void register_lua_bindings(lua_State* L) {
        lua_newtable(L);
        lua_pushcfunction(L, l_clear);        lua_setfield(L, -2, "clear");
        lua_pushcfunction(L, l_text);         lua_setfield(L, -2, "text");
        lua_pushcfunction(L, l_rect);         lua_setfield(L, -2, "rect");
        lua_pushcfunction(L, l_circle);       lua_setfield(L, -2, "circle");
        lua_pushcfunction(L, l_btn);          lua_setfield(L, -2, "btn");
        lua_pushcfunction(L, l_imu);          lua_setfield(L, -2, "imu");
        lua_pushcfunction(L, l_gyro);         lua_setfield(L, -2, "gyro");
        lua_pushcfunction(L, l_mag);          lua_setfield(L, -2, "mag");
        lua_pushcfunction(L, l_temp);         lua_setfield(L, -2, "temp");
        lua_pushcfunction(L, l_bat);          lua_setfield(L, -2, "bat");
        lua_pushcfunction(L, l_tone);         lua_setfield(L, -2, "tone");
        lua_pushcfunction(L, l_millis);       lua_setfield(L, -2, "millis");
        lua_pushcfunction(L, l_delay);        lua_setfield(L, -2, "delay");
        lua_pushcfunction(L, l_led);          lua_setfield(L, -2, "led");
        lua_pushcfunction(L, l_touch);        lua_setfield(L, -2, "touch");
        lua_pushcfunction(L, l_wifi_connect); lua_setfield(L, -2, "wifi_connect");
        lua_pushcfunction(L, l_wifi_status);  lua_setfield(L, -2, "wifi_status");
        lua_pushcfunction(L, l_wifi_scan);    lua_setfield(L, -2, "wifi_scan");
        lua_pushcfunction(L, l_wifi_decloak); lua_setfield(L, -2, "wifi_decloak");
        lua_pushcfunction(L, l_http_get);     lua_setfield(L, -2, "http_get");
        lua_pushcfunction(L, l_udp_bind);     lua_setfield(L, -2, "udp_bind");
        lua_pushcfunction(L, l_udp_send);     lua_setfield(L, -2, "udp_send");
        lua_pushcfunction(L, l_udp_recv);     lua_setfield(L, -2, "udp_recv");
        lua_pushcfunction(L, l_i2c_scan);     lua_setfield(L, -2, "i2c_scan");
        lua_pushcfunction(L, l_pin_mode);     lua_setfield(L, -2, "pin_mode");
        lua_pushcfunction(L, l_pin_read);     lua_setfield(L, -2, "pin_read");
        lua_pushcfunction(L, l_pin_write);    lua_setfield(L, -2, "pin_write");
        lua_pushcfunction(L, l_adc_read);     lua_setfield(L, -2, "adc_read");
        lua_pushcfunction(L, l_read_file);    lua_setfield(L, -2, "read_file");
        lua_pushcfunction(L, l_write_file);   lua_setfield(L, -2, "write_file");
        lua_pushcfunction(L, l_append_file);  lua_setfield(L, -2, "append_file");
        lua_pushcfunction(L, l_ble_airtag);   lua_setfield(L, -2, "ble_airtag");
        lua_pushcfunction(L, l_record_wav);   lua_setfield(L, -2, "record_wav");
        lua_pushcfunction(L, l_mic_level);    lua_setfield(L, -2, "mic_level");
        lua_pushcfunction(L, l_mem);          lua_setfield(L, -2, "mem");
        lua_pushcfunction(L, l_gc);           lua_setfield(L, -2, "gc");
        lua_pushcfunction(L, l_backlight);    lua_setfield(L, -2, "backlight");
        lua_pushcfunction(L, l_ble_scan);     lua_setfield(L, -2, "ble_scan");
        lua_pushcfunction(L, l_wifi_sniff);   lua_setfield(L, -2, "wifi_sniff");
        lua_pushcfunction(L, l_espnow_init);  lua_setfield(L, -2, "espnow_init");
        lua_pushcfunction(L, l_espnow_send);  lua_setfield(L, -2, "espnow_send");
        lua_pushcfunction(L, l_espnow_recv);  lua_setfield(L, -2, "espnow_recv");
        lua_pushcfunction(L, l_espnow_stop);  lua_setfield(L, -2, "espnow_stop");
        lua_setglobal(L, "meow");
    }

    /* ══════════════════════════════════════════════════════════════════
     *  Wasm3 Host Bindings (env.*)
     * ══════════════════════════════════════════════════════════════════ */
    m3ApiRawFunction(m3_meow_clear) {
        m3ApiGetArg(uint32_t, col);
        if (s_dev) s_dev->Lcd.fillScreen((uint16_t)col);
        m3ApiSuccess();
    }

    m3ApiRawFunction(m3_meow_btn_a) {
        m3ApiReturnType(uint32_t);
        bool pressed = s_dev && (s_dev->button.A.pressed() || s_dev->button.A.state() == Button_Class::PRESSED);
        m3ApiReturn(pressed ? 1 : 0);
    }

    m3ApiRawFunction(m3_meow_btn_b) {
        m3ApiReturnType(uint32_t);
        bool pressed = s_dev && (s_dev->button.B.pressed() || s_dev->button.B.state() == Button_Class::PRESSED);
        m3ApiReturn(pressed ? 1 : 0);
    }

    m3ApiRawFunction(m3_meow_tone) {
        m3ApiGetArg(uint32_t, freq);
        m3ApiGetArg(uint32_t, dur);
        if (s_dev) {
            if (!s_dev->speaker.isEnabled()) s_dev->speaker.begin();
            s_dev->speaker.tone(freq, dur);
        }
        m3ApiSuccess();
    }

    m3ApiRawFunction(m3_meow_millis) {
        m3ApiReturnType(uint32_t);
        m3ApiReturn((uint32_t)millis());
    }

    m3ApiRawFunction(m3_meow_delay) {
        m3ApiGetArg(uint32_t, ms);
        delay(ms);
        m3ApiSuccess();
    }

    m3ApiRawFunction(m3_meow_pixel) {
        m3ApiGetArg(int32_t, x);
        m3ApiGetArg(int32_t, y);
        m3ApiGetArg(uint32_t, col);
        if (s_dev) s_dev->Lcd.drawPixel(x, y, (uint16_t)col);
        m3ApiSuccess();
    }

    m3ApiRawFunction(m3_meow_rect) {
        m3ApiGetArg(int32_t, x);
        m3ApiGetArg(int32_t, y);
        m3ApiGetArg(int32_t, w);
        m3ApiGetArg(int32_t, h);
        m3ApiGetArg(uint32_t, col);
        m3ApiGetArg(uint32_t, fill);
        if (s_dev) {
            if (fill) s_dev->Lcd.fillRect(x, y, w, h, (uint16_t)col);
            else      s_dev->Lcd.drawRect(x, y, w, h, (uint16_t)col);
        }
        m3ApiSuccess();
    }

    m3ApiRawFunction(m3_meow_circle) {
        m3ApiGetArg(int32_t, x);
        m3ApiGetArg(int32_t, y);
        m3ApiGetArg(int32_t, r);
        m3ApiGetArg(uint32_t, col);
        m3ApiGetArg(uint32_t, fill);
        if (s_dev) {
            if (fill) s_dev->Lcd.fillCircle(x, y, r, (uint16_t)col);
            else      s_dev->Lcd.drawCircle(x, y, r, (uint16_t)col);
        }
        m3ApiSuccess();
    }

    m3ApiRawFunction(m3_meow_btn) {
        m3ApiReturnType(uint32_t);
        m3ApiGetArg(uint32_t, btn_id);
        bool pressed = false;
        switch (btn_id) {
            case 0: pressed = (digitalRead(HAL_PIN_BTN_A) == LOW); break;
            case 1: pressed = (digitalRead(HAL_PIN_BTN_B) == LOW); break;
            case 2: pressed = (digitalRead(HAL_PIN_JOY_UP) == LOW); break;
            case 3: pressed = (digitalRead(HAL_PIN_JOY_DOWN) == LOW); break;
            case 4: pressed = (digitalRead(HAL_PIN_JOY_LEFT) == LOW); break;
            case 5: pressed = (digitalRead(HAL_PIN_JOY_RIGHT) == LOW); break;
            default: break;
        }
        m3ApiReturn(pressed ? 1 : 0);
    }

    m3ApiRawFunction(m3_meow_text) {
        m3ApiGetArg(int32_t, x);
        m3ApiGetArg(int32_t, y);
        m3ApiGetArgMem(const char*, str);
        m3ApiGetArg(uint32_t, col);
        if (s_dev && str) {
            s_dev->Lcd.setFont(&fonts::efontCN_16);
            s_dev->Lcd.setTextColor((uint16_t)col);
            s_dev->Lcd.setCursor(x, y);
            s_dev->Lcd.print(str);
        }
        m3ApiSuccess();
    }

    static bool link_wasm3_bindings(IM3Module module) {
        m3_LinkRawFunction(module, "env", "meow_clear",  "v(i)",      &m3_meow_clear);
        m3_LinkRawFunction(module, "env", "meow_text",   "v(iiii)",   &m3_meow_text);
        m3_LinkRawFunction(module, "env", "meow_pixel",  "v(iii)",    &m3_meow_pixel);
        m3_LinkRawFunction(module, "env", "meow_rect",   "v(iiiiii)", &m3_meow_rect);
        m3_LinkRawFunction(module, "env", "meow_circle", "v(iiiii)",  &m3_meow_circle);
        m3_LinkRawFunction(module, "env", "meow_btn",    "i(i)",      &m3_meow_btn);
        m3_LinkRawFunction(module, "env", "meow_btn_a",  "i()",       &m3_meow_btn_a);
        m3_LinkRawFunction(module, "env", "meow_btn_b",  "i()",       &m3_meow_btn_b);
        m3_LinkRawFunction(module, "env", "meow_tone",   "v(ii)",     &m3_meow_tone);
        m3_LinkRawFunction(module, "env", "meow_millis", "i()",       &m3_meow_millis);
        m3_LinkRawFunction(module, "env", "meow_delay",  "v(i)",      &m3_meow_delay);
        return true;
    }

    /* ══════════════════════════════════════════════════════════════════
     *  AppLoader Implementation
     * ══════════════════════════════════════════════════════════════════ */
    AppLoader::AppLoader(DEVICES* device) : _device(device)
    {
        setAppInfo().name = "SD Apps";
        s_dev = device;
    }

    void AppLoader::onOpen()
    {
        s_dev = _device;
        _isRunningApp = false;
        _selectedIdx = 0;
        _scrollOffset = 0;
        _appList.clear();

        _scanSdApps();
        _drawBrowser();
    }

    void AppLoader::onClose()
    {
        _isRunningApp = false;
        release_hardware_drivers();
    }

    void AppLoader::onRunning()
    {
        if (!_isRunningApp) {
            _handleBrowserInput();
        }
    }

    void AppLoader::_scanSdApps()
    {
        _appList.clear();
        File dir = SD_MMC.open("/apps");
        if (!dir || !dir.isDirectory()) {
            if (dir) dir.close();
            return;
        }

        File file = dir.openNextFile();
        while (file) {
            std::string name = file.name();
            // Basename extraction
            size_t slash = name.find_last_of('/');
            std::string base = (slash != std::string::npos) ? name.substr(slash + 1) : name;

            if (!file.isDirectory()) {
                if (base.length() > 4 && base.substr(base.length() - 4) == ".lua") {
                    _appList.push_back({base, file.path(), AppFileType::Lua, file.size()});
                }
                else if (base.length() > 5 && base.substr(base.length() - 5) == ".wasm") {
                    _appList.push_back({base, file.path(), AppFileType::Wasm, file.size()});
                }
            } else {
                // Check if directory contains main.lua or main.wasm
                std::string luaPath = std::string(file.path()) + "/main.lua";
                std::string wasmPath = std::string(file.path()) + "/main.wasm";
                if (SD_MMC.exists(luaPath.c_str())) {
                    _appList.push_back({base + " [pkg]", luaPath, AppFileType::Lua, 0});
                } else if (SD_MMC.exists(wasmPath.c_str())) {
                    _appList.push_back({base + " [pkg]", wasmPath, AppFileType::Wasm, 0});
                }
            }

            File next = dir.openNextFile();
            file.close();
            file = next;
        }
        dir.close();
    }

    void AppLoader::_drawBrowser()
    {
        auto& Lcd = _device->Lcd;
        Lcd.fillScreen(COL_BG);

        // Header
        Lcd.fillRect(0, 0, 320, 26, COL_PANEL);
        Lcd.drawFastHLine(0, 26, 320, COL_BORDER);
        Lcd.setFont(&fonts::efontCN_16);
        Lcd.setTextColor(COL_LIME, COL_PANEL);
        Lcd.setCursor(10, 4);
        Lcd.printf("DYNAMIC SD APPS (/apps/) [%d Found]", (int)_appList.size());

        // Footer with dynamic Memory Health Monitor HUD
        Lcd.fillRect(0, 216, 320, 24, COL_PANEL);
        Lcd.drawFastHLine(0, 215, 320, COL_BORDER);
        Lcd.setFont(&fonts::Font0);
        Lcd.setTextColor(COL_TEXT, COL_PANEL);
        Lcd.setCursor(6, 223);
        uint32_t freeSram = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
        uint32_t maxBlock = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
        uint32_t freePsram = (psramFound() ? heap_caps_get_free_size(MALLOC_CAP_SPIRAM) : 0) / 1024;
        Lcd.printf("[^v]Sel [A]Run [B]Exit | SRAM:%uK(max %uK) PSRAM:%uK", freeSram, maxBlock, freePsram);

        if (_appList.empty()) {
            Lcd.setFont(&fonts::efontCN_16);
            Lcd.setTextColor(COL_ORANGE, COL_BG);
            Lcd.setCursor(40, 80);
            Lcd.print("No .lua or .wasm apps found!");
            Lcd.setTextColor(COL_MUTED, COL_BG);
            Lcd.setCursor(40, 110);
            Lcd.print("Drop apps into K:\\apps\\ on your SD");
            Lcd.setCursor(40, 135);
            Lcd.print("Supports: .lua scripts / .wasm bins");
            return;
        }

        const int startY = 34;
        const int rowH   = 34;
        const int visibleRows = 5;

        for (int i = 0; i < visibleRows && (i + _scrollOffset) < (int)_appList.size(); i++) {
            int idx = i + _scrollOffset;
            bool sel = (idx == _selectedIdx);
            int y = startY + (i * rowH);

            if (sel) {
                Lcd.fillRoundRect(8, y, 304, rowH - 4, 4, COL_LIME);
                Lcd.setTextColor(COL_BG, COL_LIME);
            } else {
                Lcd.fillRoundRect(8, y, 304, rowH - 4, 4, COL_PANEL);
                Lcd.drawRoundRect(8, y, 304, rowH - 4, 4, COL_BORDER);
                Lcd.setTextColor(COL_TEXT, COL_PANEL);
            }

            // Tag badge
            Lcd.setFont(&fonts::efontCN_14);
            const char* tag = (_appList[idx].type == AppFileType::Lua) ? "[LUA]" : "[WASM]";
            uint16_t tagCol = (_appList[idx].type == AppFileType::Lua) ? (sel ? COL_BG : COL_CYAN) : (sel ? COL_BG : COL_ORANGE);
            Lcd.setTextColor(tagCol);
            Lcd.setCursor(16, y + 6);
            Lcd.print(tag);

            // Filename
            Lcd.setTextColor(sel ? COL_BG : COL_TEXT);
            Lcd.setCursor(75, y + 6);
            Lcd.print(_appList[idx].filename.c_str());

            // Size
            if (_appList[idx].fileSize > 0) {
                Lcd.setFont(&fonts::Font0);
                Lcd.setCursor(260, y + 10);
                Lcd.printf("%u KB", (unsigned)(_appList[idx].fileSize / 1024));
            }
        }
    }

    void AppLoader::_handleBrowserInput()
    {
        if (_appList.empty()) return;

        bool changed = false;
        if (_device->button.Up.pressed()) {
            if (_selectedIdx > 0) {
                _selectedIdx--;
                if (_selectedIdx < _scrollOffset) _scrollOffset = _selectedIdx;
                changed = true;
            }
        }
        else if (_device->button.Down.pressed()) {
            if (_selectedIdx < (int)_appList.size() - 1) {
                _selectedIdx++;
                if (_selectedIdx >= _scrollOffset + 5) _scrollOffset = _selectedIdx - 4;
                changed = true;
            }
        }

        if (changed) {
            _drawBrowser();
            delay(100);
        }

        if (_device->button.A.pressed()) {
            const auto& item = _appList[_selectedIdx];
            _runningFile = item.filename;
            if (item.type == AppFileType::Lua) {
                _launchLua(item.path.c_str());
            } else if (item.type == AppFileType::Wasm) {
                _launchWasm(item.path.c_str());
            }
        }
    }

    /* ══════════════════════════════════════════════════════════════════
     *  Execution: Lua 5.4.7
     * ══════════════════════════════════════════════════════════════════ */
    bool AppLoader::_launchLua(const char* fullpath)
    {
        _isRunningApp = true;
        _device->Lcd.fillScreen(COL_BG);

        File f = SD_MMC.open(fullpath, FILE_READ);
        if (!f) {
            _drawError("Failed to open Lua file!");
            _isRunningApp = false;
            return false;
        }

        size_t size = f.size();
        char* buffer = (char*)(psramFound() ? ps_malloc(size + 1) : malloc(size + 1));
        if (!buffer) {
            f.close();
            _drawError("OOM: Script Buffer Fail");
            _isRunningApp = false;
            return false;
        }
        f.read((uint8_t*)buffer, size);
        buffer[size] = '\0';
        f.close();

        // Instantiate Lua VM strictly in 8MB Octal PSRAM
        lua_State* L = lua_newstate(lua_psram_alloc, nullptr);
        if (!L) {
            free(buffer);
            _drawError("Lua OOM - Out of memory!");
            _isRunningApp = false;
            return false;
        }

        luaL_openlibs(L);
        register_lua_bindings(L);

        // Load script into bytecode and immediately release raw text buffer
        int status = luaL_loadstring(L, buffer);
        free(buffer);
        if (status != LUA_OK) {
            const char* err = lua_tostring(L, -1);
            _drawError(err ? err : "Lua Syntax Error");
            lua_close(L);
            release_hardware_drivers();
            _isRunningApp = false;
            return false;
        }

        // Run top-level script (initializes variables and defines on_loop)
        status = lua_pcall(L, 0, 0, 0);
        if (status != LUA_OK) {
            const char* err = lua_tostring(L, -1);
            _drawError(err ? err : "Lua Exec Error");
            lua_close(L);
            release_hardware_drivers();
            _isRunningApp = false;
            return false;
        }

        // Event loop: calls on_loop() function in Lua repeatedly if defined
        bool hasLoop = false;
        lua_getglobal(L, "on_loop");
        if (lua_isfunction(L, -1)) hasLoop = true;
        lua_pop(L, 1);

        uint32_t b_held_start = 0;
        while (_isRunningApp) {
            usb_manager_poll();
            if (_device) _device->button.update();

            // Direct hardware check on Button B (GPIO 4, active-low)
            if (digitalRead(HAL_PIN_BTN_B) == LOW) {
                if (b_held_start == 0) {
                    b_held_start = millis();
                } else if (millis() - b_held_start > 400) { // 400ms hold = Exit
                    if (_device) {
                        if (!_device->speaker.isEnabled()) _device->speaker.begin();
                        _device->speaker.tone(1200, 60);
                    }
                    delay(80);
                    break;
                }
            } else {
                b_held_start = 0;
            }

            if (hasLoop) {
                lua_getglobal(L, "on_loop");
                if (lua_pcall(L, 0, 1, 0) != LUA_OK) {
                    const char* err = lua_tostring(L, -1);
                    _drawError(err ? err : "Runtime error in on_loop()");
                    lua_pop(L, 1);
                    break;
                }
                bool keepRunning = true;
                if (lua_isboolean(L, -1) && !lua_toboolean(L, -1)) {
                    keepRunning = false;
                }
                lua_pop(L, 1);
                if (!keepRunning) break;
            } else {
                // One-shot script completed
                delay(100);
            }
            delay(10);
        }

        // Double sweep GC to flush userdata and finalizers
        lua_gc(L, LUA_GCCOLLECT, 0);
        lua_gc(L, LUA_GCCOLLECT, 0);
        lua_close(L);
        release_hardware_drivers();
        _isRunningApp = false;
        _drawBrowser();
        return true;
    }

    /* ══════════════════════════════════════════════════════════════════
     *  Execution: WASM (Wasm3)
     * ══════════════════════════════════════════════════════════════════ */
    bool AppLoader::_launchWasm(const char* fullpath)
    {
        _isRunningApp = true;
        _device->Lcd.fillScreen(COL_BG);

        File f = SD_MMC.open(fullpath, FILE_READ);
        if (!f) {
            _drawError("Failed to open WASM binary!");
            _isRunningApp = false;
            return false;
        }

        size_t size = f.size();
        uint8_t* wasmBytes = nullptr;
        if (psramFound()) {
            wasmBytes = (uint8_t*)ps_malloc(size);
        }
        if (!wasmBytes) {
            wasmBytes = (uint8_t*)malloc(size);
        }
        if (!wasmBytes) {
            f.close();
            _drawError("Failed to allocate RAM for WASM!");
            _isRunningApp = false;
            return false;
        }
        f.read(wasmBytes, size);
        f.close();

        IM3Environment env = m3_NewEnvironment();
        if (!env) {
            free(wasmBytes);
            _drawError("Failed to create Wasm3 Env!");
            _isRunningApp = false;
            return false;
        }

        IM3Runtime runtime = m3_NewRuntime(env, 16 * 1024, NULL);
        if (!runtime) {
            m3_FreeEnvironment(env);
            free(wasmBytes);
            _drawError("Failed to create Wasm3 Runtime!");
            _isRunningApp = false;
            return false;
        }

        IM3Module module;
        M3Result result = m3_ParseModule(env, &module, wasmBytes, size);
        if (result) {
            _drawError(result);
            m3_FreeRuntime(runtime);
            m3_FreeEnvironment(env);
            free(wasmBytes);
            _isRunningApp = false;
            return false;
        }

        result = m3_LoadModule(runtime, module);
        if (result) {
            _drawError(result);
            m3_FreeRuntime(runtime);
            m3_FreeEnvironment(env);
            free(wasmBytes);
            _isRunningApp = false;
            return false;
        }

        link_wasm3_bindings(module);

        IM3Function fMain;
        result = m3_FindFunction(&fMain, runtime, "main");
        if (!result && fMain) {
            M3Result resMain = m3_CallV(fMain);
            if (resMain) {
                _drawError(resMain);
                m3_FreeRuntime(runtime);
                m3_FreeEnvironment(env);
                free(wasmBytes);
                _isRunningApp = false;
                _drawBrowser();
                return false;
            }
        }

        IM3Function fLoop;
        result = m3_FindFunction(&fLoop, runtime, "on_loop");
        if (!result && fLoop) {
            uint32_t b_held_start = 0;
            while (_isRunningApp) {
                usb_manager_poll();
                if (_device) _device->button.update();
                if (digitalRead(HAL_PIN_BTN_B) == LOW) {
                    if (b_held_start == 0) b_held_start = millis();
                    else if (millis() - b_held_start > 400) {
                        if (_device) {
                            if (!_device->speaker.isEnabled()) _device->speaker.begin();
                            _device->speaker.tone(1200, 60);
                        }
                        delay(80);
                        break;
                    }
                } else {
                    b_held_start = 0;
                }

                M3Result resLoop = m3_CallV(fLoop);
                if (resLoop) {
                    _drawError(resLoop);
                    break;
                }
                delay(10);
            }
        }

        m3_FreeRuntime(runtime);
        m3_FreeEnvironment(env);
        free(wasmBytes);
        release_hardware_drivers();

        _isRunningApp = false;
        _drawBrowser();
        return true;
    }

    void AppLoader::_drawError(const char* msg)
    {
        auto& Lcd = _device->Lcd;
        Lcd.fillScreen(COL_BG);
        Lcd.fillRoundRect(20, 50, 280, 140, 6, COL_PANEL);
        Lcd.drawRoundRect(20, 50, 280, 140, 6, COL_RED);

        Lcd.setFont(&fonts::efontCN_16);
        Lcd.setTextColor(COL_RED, COL_PANEL);
        Lcd.setCursor(40, 65);
        Lcd.print("[ RUNTIME ERROR ]");

        Lcd.setTextColor(COL_TEXT, COL_PANEL);
        Lcd.setCursor(35, 95);
        Lcd.print(msg);

        Lcd.setTextColor(COL_MUTED, COL_PANEL);
        Lcd.setCursor(40, 155);
        Lcd.print("Press [B] to return");

        while (true) {
            usb_manager_poll();
            if (_device) {
                _device->button.update();
                if (_device->button.B.pressed() || _device->button.A.pressed()) break;
            }
            delay(20);
        }
    }
}
