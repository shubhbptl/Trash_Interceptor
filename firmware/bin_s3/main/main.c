// bin_s3: ESP32-S3 runs its own Wi-Fi network (softAP) and streams frames to the Mac over UDP.
//
// How the link works:
//   1. The S3 creates the network "trashbin" (password below). The Mac joins it.
//   2. The Mac's receiver sends "HELLO" to 192.168.4.1:5005 once a second.
//   3. The S3 remembers where HELLO came from and streams frames there.
//
// USE_CAMERA 0 = send fake 8 KB frames (test the Wi-Fi link first)
// USE_CAMERA 1 = send real QVGA JPEG frames from the camera

#define USE_CAMERA   1

#define AP_SSID      "trashbin"
#define AP_PASS      "trashbin123"   // at least 8 characters
#define AP_CHANNEL   6               // the ESP-NOW bridge must use the same channel
#define UDP_PORT     5005
#define MAC_PORT     5006 
#define CHUNK        1400            // payload bytes per UDP packet (fits one Wi-Fi frame)

#include <string.h>
#include <errno.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_mac.h"      // MACSTR / MAC2STR
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "lwip/sockets.h"
#if USE_CAMERA
#include "esp_camera.h"
#endif

static const char *TAG = "bin";

static int sock = -1;
static struct sockaddr_in mac_addr;
static volatile bool have_mac = false;

// 18-byte header in front of every chunk. The Mac's receiver unpacks it with '<2sIHHII'.
typedef struct __attribute__((packed)) {
    char     magic[2];   // "TB"
    uint32_t frame;      // frame number
    uint16_t idx;        // chunk index within the frame
    uint16_t count;      // total chunks in this frame
    uint32_t ts_ms;      // capture time on the S3, ms since boot
    uint32_t len;        // total frame size in bytes
} hdr_t;

// ---------------------------------------------------------------- Wi-Fi (softAP)

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = data;
        ESP_LOGI(TAG, "device joined: " MACSTR, MAC2STR(e->mac));
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        ESP_LOGI(TAG, "device left");
        have_mac = false;
    }
}

static void ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ip_event_assigned_ip_to_client_t *e = data;
    mac_addr.sin_family = AF_INET;
    mac_addr.sin_port = htons(MAC_PORT);
    mac_addr.sin_addr.s_addr = e->ip.addr;
    have_mac = true;
    ESP_LOGI(TAG, "Mac joined as " IPSTR ", streaming to port %d", IP2STR(&e->ip), MAC_PORT);
}

static void wifi_init_ap(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &wifi_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT,
                                                    &ip_event, NULL, NULL));

    wifi_config_t ap = { 0 };
    strcpy((char *)ap.ap.ssid, AP_SSID);
    ap.ap.ssid_len = strlen(AP_SSID);
    strcpy((char *)ap.ap.password, AP_PASS);
    ap.ap.channel = AP_CHANNEL;
    ap.ap.max_connection = 1;               // only the Mac
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.beacon_interval = 60;   // ms between beacons (the minimum allowed)
    ap.ap.dtim_period = 1;         // release held packets at every beacon, not every 2nd

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);          // no power saving: lower, steadier delay

    ESP_LOGI(TAG, "AP up: ssid=%s channel=%d, S3 is 192.168.4.1", AP_SSID, AP_CHANNEL);
}

// ---------------------------------------------------------------- Camera

#if USE_CAMERA
// Pin map for ESP32-S3-EYE style boards (also used by many Freenove ESP32-S3 CAM boards).
// CHECK THESE AGAINST YOUR BOARD'S PINOUT before flashing.
static esp_err_t camera_init(void)
{
    camera_config_t c = {
        .pin_pwdn = -1,  .pin_reset = -1,  .pin_xclk = 15,
        .pin_sccb_sda = 4, .pin_sccb_scl = 5,
        .pin_d7 = 16, .pin_d6 = 17, .pin_d5 = 18, .pin_d4 = 12,
        .pin_d3 = 10, .pin_d2 = 8,  .pin_d1 = 9,  .pin_d0 = 11,
        .pin_vsync = 6, .pin_href = 7, .pin_pclk = 13,

        .xclk_freq_hz = 26000000,          // try raising later and watch the fps log
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,

        .pixel_format = PIXFORMAT_JPEG,
        .frame_size = FRAMESIZE_QVGA,      // 320 x 240
        .jpeg_quality = 20,                // higher number = smaller frames
        .fb_count = 3,
        .fb_location = CAMERA_FB_IN_PSRAM, // try CAMERA_FB_IN_DRAM once everything works
        .grab_mode = CAMERA_GRAB_LATEST,   // never send a stale frame
    };
    esp_err_t err = esp_camera_init(&c);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "camera init failed: 0x%x (check pins and PSRAM)", err);
        return err;
    }
    sensor_t *s = esp_camera_sensor_get();
    if (s) {
        s->set_exposure_ctrl(s, 1);        // auto exposure on for now; go manual later for less blur
        s->set_aec2(s, 0);
    }
    return ESP_OK;
}
#endif

// ---------------------------------------------------------------- UDP

static void udp_init(void)
{
    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_port = htons(UDP_PORT),
                              .sin_addr.s_addr = htonl(INADDR_ANY) };
    bind(sock, (struct sockaddr *)&me, sizeof(me));
}

// Waits for "HELLO" from the Mac and remembers its address and port.
static void hello_task(void *arg)
{
    char buf[32];
    while (1) {
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &flen);
        if (n >= 5 && memcmp(buf, "HELLO", 5) == 0) {
            if (!have_mac || from.sin_addr.s_addr != mac_addr.sin_addr.s_addr ||
                from.sin_port != mac_addr.sin_port) {
                ESP_LOGI(TAG, "streaming to %s:%d", inet_ntoa(from.sin_addr), ntohs(from.sin_port));
            }
            mac_addr = from;
            have_mac = true;
        }
    }
}

// Sends one chunk; retries briefly if the Wi-Fi send buffers are full.
static bool send_chunk(const uint8_t *pkt, size_t len)
{
    for (int tries = 0; tries < 4; tries++) {
        if (sendto(sock, pkt, len, 0, (struct sockaddr *)&mac_addr, sizeof(mac_addr)) >= 0) {
            return true;
        }
        if (errno != ENOMEM) return false;
        vTaskDelay(1);
    }
    return false;
}

static void stream_task(void *arg)
{
    static uint8_t pkt[sizeof(hdr_t) + CHUNK];
    uint32_t frame = 0, sent_frames = 0, failed = 0;
    int64_t t_log = esp_timer_get_time();

#if !USE_CAMERA
    static uint8_t fake[8000];
#endif

    while (1) {
        if (!have_mac) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }

#if USE_CAMERA
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) { ESP_LOGW(TAG, "no frame"); continue; }
        const uint8_t *data = fb->buf;
        uint32_t len = fb->len;
#else
        memset(fake, (uint8_t)frame, sizeof(fake));   // fake 8 KB frame, about one QVGA JPEG
        const uint8_t *data = fake;
        uint32_t len = sizeof(fake);
        vTaskDelay(pdMS_TO_TICKS(8));                 // about 120 frames per second
#endif

        uint32_t ts = (uint32_t)(esp_timer_get_time() / 1000);
        uint16_t count = (len + CHUNK - 1) / CHUNK;
        bool ok = true;
        for (uint16_t i = 0; i < count && ok; i++) {
            uint32_t off = (uint32_t)i * CHUNK;
            uint32_t n = (len - off) < CHUNK ? (len - off) : CHUNK;
            hdr_t h = { .magic = {'T', 'B'}, .frame = frame, .idx = i, .count = count,
                        .ts_ms = ts, .len = len };
            memcpy(pkt, &h, sizeof(h));
            memcpy(pkt + sizeof(h), data + off, n);
            ok = send_chunk(pkt, sizeof(h) + n);
        }

#if USE_CAMERA
        esp_camera_fb_return(fb);
#endif
        if (ok) sent_frames++; else failed++;
        frame++;

        int64_t now = esp_timer_get_time();
        if (now - t_log > 2000000) {
            ESP_LOGI(TAG, "sent %.1f fps, %lu frames failed, last frame %lu bytes",
                     sent_frames * 1e6 / (now - t_log), (unsigned long)failed, (unsigned long)len);
            sent_frames = 0; failed = 0; t_log = now;
        }
    }
}

// ---------------------------------------------------------------- main

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

#if USE_CAMERA
    if (camera_init() != ESP_OK) return;
#endif
    wifi_init_ap();
    udp_init();

    xTaskCreatePinnedToCore(hello_task, "hello", 3072, NULL, 4, NULL, 0);
    xTaskCreatePinnedToCore(stream_task, "stream", 6144, NULL, 5, NULL, 1);
}