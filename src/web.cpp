#include <Arduino.h>
#include <string.h>
#include <esp_event.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>
#include <nvs.h>

#include "dns.h"
#include "page.h"
#include "screen.h"
#include "web.h"

BoardInfo board;

static esp_netif_t *sta_if, *ap_if;
static char ssid[33], pass[65], ap_ssid[16], ap_pass[12];
static volatile bool connected, ap_on, trying;   // trying: проверяем сеть, введённую на странице
static volatile uint8_t fail_reason;
static volatile uint32_t retry_at, ap_off_at, down_since;
static volatile uint32_t sta_ip, ap_joins;
static QueueHandle_t jobs;
static httpd_handle_t server;

// ---------- Wi-Fi ----------

static bool nvs_str(const char *key, char *buf, size_t cap, bool write) {
  nvs_handle_t h;
  if (nvs_open("guppy", write ? NVS_READWRITE : NVS_READONLY, &h) != ESP_OK) return false;
  const esp_err_t e = write ? nvs_set_str(h, key, buf) : nvs_get_str(h, key, buf, &cap);
  if (write && e == ESP_OK) nvs_commit(h);
  nvs_close(h);
  return e == ESP_OK;
}

static void set_ap(bool on) {
  ap_on = on;
  esp_wifi_set_mode(on ? WIFI_MODE_APSTA : WIFI_MODE_STA);
  if (!on) return;
  wifi_config_t c = {};
  strcpy((char *)c.ap.ssid, ap_ssid);
  strcpy((char *)c.ap.password, ap_pass);
  c.ap.authmode = WIFI_AUTH_WPA2_PSK;
  c.ap.max_connection = 2;
  c.ap.channel = 6;
  esp_wifi_set_config(WIFI_IF_AP, &c);
  esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20);  // узкая полоса: видна всем телефонам
}

static void join() {
  wifi_config_t c = {};
  memcpy(c.sta.ssid, ssid, strnlen(ssid, 32));
  memcpy(c.sta.password, pass, strnlen(pass, 64));
  c.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
  c.sta.pmf_cfg.capable = true;
  c.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  c.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  esp_wifi_set_config(WIFI_IF_STA, &c);
  esp_wifi_connect();
}

static void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    sta_ip = ((ip_event_got_ip_t *)data)->ip_info.ip.addr;
    connected = true;
    fail_reason = 0;
    if (ap_on) ap_off_at = millis() + 120000;  // чтобы страница настройки успела показать новый адрес
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
    ap_joins = ap_joins + 1;
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    fail_reason = ((wifi_event_sta_disconnected_t *)data)->reason;
    if (connected) down_since = millis();
    connected = false;
    ap_off_at = 0;
    retry_at = millis() + (trying ? 500 : ap_on ? 30000 : 3000);
  }
}

bool web_wifi_begin() {
  jobs = xQueueCreate(2, sizeof(WebJob *));
  if (!jobs || esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK) return false;
  ap_if = esp_netif_create_default_wifi_ap();
  sta_if = esp_netif_create_default_wifi_sta();
  esp_netif_set_hostname(sta_if, "domovoy");
  wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT();
  c.static_rx_buf_num = 4;
  c.dynamic_rx_buf_num = 8;
  c.dynamic_tx_buf_num = 8;
  c.ampdu_rx_enable = c.ampdu_tx_enable = 0;
  c.nvs_enable = 0;
  if (esp_wifi_init(&c) != ESP_OK) return false;
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr);

  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  snprintf(ap_ssid, sizeof(ap_ssid), "Domovoy-%02X%02X", mac[4], mac[5]);
  if (!nvs_str("ap_pass", ap_pass, sizeof(ap_pass), false) || strlen(ap_pass) != 8) {
    esp_fill_random(mac, 4);
    snprintf(ap_pass, sizeof(ap_pass), "%08lu", (unsigned long)(*(uint32_t *)mac % 100000000));
    nvs_str("ap_pass", ap_pass, sizeof(ap_pass), true);
  }
  if (!nvs_str("ssid", ssid, sizeof(ssid), false) || !nvs_str("pass", pass, sizeof(pass), false)) ssid[0] = 0;

  // Телефон получает нашу плату как DNS, и страница открывается сама.
  esp_netif_dns_info_t dns = {};
  dns.ip.u_addr.ip4.addr = inet_addr("192.168.4.1");
  uint8_t offer = 2;
  esp_netif_dhcps_stop(ap_if);
  esp_netif_dhcps_option(ap_if, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
  esp_netif_set_dns_info(ap_if, ESP_NETIF_DNS_MAIN, &dns);
  esp_netif_dhcps_start(ap_if);

  set_ap(!ssid[0]);
  if (esp_wifi_start() != ESP_OK) return false;
  esp_wifi_set_ps(WIFI_PS_NONE);
  down_since = millis();
  if (ssid[0]) join();
  return true;
}

void web_loop() {
  static uint32_t try_since;
  static bool was_trying;
  const uint32_t now = millis();
  if (trying && !was_trying) try_since = now;
  was_trying = trying;
  if (trying && connected) {
    nvs_str("ssid", ssid, sizeof(ssid), true);
    nvs_str("pass", pass, sizeof(pass), true);
    trying = false;
  }
  if (trying && now - try_since > 25000) { trying = false; ssid[0] = 0; retry_at = 0; esp_wifi_disconnect(); }
  if (retry_at && (int32_t)(now - retry_at) >= 0) {
    retry_at = 0;
    if (ssid[0] && !connected) esp_wifi_connect();
  }
  // Роутер принял плату, но адрес не выдал (сам ещё включается): события об этом нет, пробуем заново.
  static uint32_t moving;
  if (connected || trying || retry_at || !ssid[0]) moving = now;
  if (now - moving > 20000) { moving = now; retry_at = now + 500; esp_wifi_disconnect(); }
  // Десять минут без сети: последнее средство - перезапуск, если никто не занят настройкой.
  if (!connected && !trying && ssid[0] && now - down_since > 600000) {
    wifi_sta_list_t l = {};
    if (!ap_on || esp_wifi_ap_get_sta_list(&l) != ESP_OK || !l.num) ESP.restart();
  }
  if (!connected && !ap_on && now - down_since > 40000) set_ap(true);  // сети нет: пускаем к настройке
  if (ap_off_at && (int32_t)(now - ap_off_at) >= 0) { ap_off_at = 0; if (connected) set_ap(false); }
}

void web_forget() {
  nvs_handle_t h;
  if (nvs_open("guppy", NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_key(h, "ssid"); nvs_erase_key(h, "pass");
    nvs_commit(h); nvs_close(h);
  }
  delay(200);
  ESP.restart();
}

#ifdef SELFTEST
// Как будто роутер принял плату, но адрес не выдал: связи нет, и события об этом тоже нет.
void web_drop() { down_since = millis(); connected = false; retry_at = 0; }
#endif

void web_print_status(Print &out) {
  if (connected) out.printf("Wi-Fi: http://domovoy.local or http://" IPSTR "\n", IP2STR((const esp_ip4_addr_t *)&sta_ip));
  else if (ssid[0]) out.printf("Wi-Fi: joining home network (last reason %d)\n", fail_reason);
  if (!ap_on) return;
  out.printf("Own network: %s, password %s, page http://192.168.4.1\n", ap_ssid, ap_pass);
  wifi_config_t c = {};
  uint8_t ch = 0;
  wifi_second_chan_t second;
  esp_wifi_get_config(WIFI_IF_AP, &c);
  esp_wifi_get_channel(&ch, &second);
  out.printf("On air: '%.32s', channel %d, hidden %d, joined %lu times since start\n", (char *)c.ap.ssid, ch, c.ap.ssid_hidden,
             (unsigned long)ap_joins);
}

void web_note(char *b, size_t cap) {
  static uint32_t home_at;  // адрес показываем первые 20 секунд после подключения
  if (!connected) home_at = 0;
  else if (!home_at) home_at = millis() | 1;
  *b = 0;
  if (trying) snprintf(b, cap, "Стучусь\nв домашнюю сеть");
  else if (ap_on && !connected) snprintf(b, cap, "Подключись к сети\n%s\nпароль %s\nи открой\n192.168.4.1", ap_ssid, ap_pass);
  else if (connected && millis() - home_at < 20000)
    snprintf(b, cap, "Я дома!\ndomovoy.local\n" IPSTR, IP2STR((const esp_ip4_addr_t *)&sta_ip));
}

// domovoy.local и DNS в сети платы
static void names_task(void *) {
  static uint8_t in[300], out[300];
  const uint8_t ap[4] = {192, 168, 4, 1};
  auto bound = [](int port) {
    const int s = socket(AF_INET, SOCK_DGRAM, 0), yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in a = {};
    a.sin_family = AF_INET; a.sin_port = htons(port);
    bind(s, (sockaddr *)&a, sizeof(a));
    return s;
  };
  const int d = bound(53), m = bound(5353);
  sockaddr_in group = {};
  group.sin_family = AF_INET; group.sin_port = htons(5353); group.sin_addr.s_addr = inet_addr("224.0.0.251");
  uint32_t joined = 0, said = 0;
  for (;;) {
    const uint32_t ip = connected ? sta_ip : 0;
    if (ip && ip != joined) {
      ip_mreq r = {};
      r.imr_multiaddr = group.sin_addr; r.imr_interface.s_addr = ip;
      setsockopt(m, IPPROTO_IP, IP_ADD_MEMBERSHIP, &r, sizeof(r));
      setsockopt(m, IPPROTO_IP, IP_MULTICAST_IF, &r.imr_interface, sizeof(r.imr_interface));
      const uint8_t ttl = 255;
      setsockopt(m, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
      said = 0;
    }
    joined = ip;
    // Общие сообщения в Wi-Fi теряются (до трети), поэтому напоминаем о себе чаще, чем имя забывают (120 с).
    if (ip && (!said || millis() - said > 25000)) {
      for (int i = 0; i < 2; i++) sendto(m, out, mdns_answer(out, (const uint8_t *)&ip, i), 0, (sockaddr *)&group, sizeof(group));
      said = millis() | 1;
    }
    fd_set f;
    FD_ZERO(&f); FD_SET(d, &f); FD_SET(m, &f);
    timeval t = {1, 0};
    if (select(max(d, m) + 1, &f, nullptr, nullptr, &t) <= 0) continue;
    sockaddr_in from;
    socklen_t fl = sizeof(from);
    if (FD_ISSET(d, &f)) {
      const int n = recvfrom(d, in, sizeof(in), 0, (sockaddr *)&from, &fl);
      const int k = ap_on ? dns_captive(in, n, out, ap) : 0;
      if (k) sendto(d, out, k, 0, (sockaddr *)&from, fl);
    }
    fl = sizeof(from);
    if (FD_ISSET(m, &f)) {
      const int n = recvfrom(m, in, sizeof(in), 0, (sockaddr *)&from, &fl);
      const int name = ip ? mdns_asks_me(in, n) : -1;
      if (name >= 0) {
        // Простые клиенты (Android) спрашивают с другого порта и ждут обычный DNS-ответ лично себе.
        int k = from.sin_port == htons(5353) ? 0 : dns_captive(in, n, out, (const uint8_t *)&ip);
        if (k) sendto(m, out, k, 0, (sockaddr *)&from, fl);
        else {
          k = mdns_answer(out, (const uint8_t *)&ip, name);
          sendto(m, out, k, 0, (sockaddr *)&from, fl);  // личное сообщение Wi-Fi переотправит, если потеряется
          sendto(m, out, k, 0, (sockaddr *)&group, sizeof(group));
        }
      }
    }
  }
}

// ---------- HTTP ----------

static esp_err_t error(httpd_req_t *r, const char *status, const char *msg) {
  char b[200];
  httpd_resp_set_status(r, status);
  httpd_resp_set_type(r, "application/json");
  snprintf(b, sizeof(b), "{\"error\":{\"message\":\"%s\",\"type\":\"domovoy_error\"}}", msg);
  return httpd_resp_sendstr(r, b);
}

// Настройку Wi-Fi принимаем только от тех, кто подключился к собственной сети платы.
static bool from_ap(httpd_req_t *r) {
  sockaddr_storage a = {};
  socklen_t n = sizeof(a);
  if (!ap_on || getsockname(httpd_req_to_sockfd(r), (sockaddr *)&a, &n)) return false;
  uint32_t ip;
  if (a.ss_family == AF_INET6) memcpy(&ip, (uint8_t *)&((sockaddr_in6 *)&a)->sin6_addr + 12, 4);
  else ip = ((sockaddr_in *)&a)->sin_addr.s_addr;
#ifdef SELFTEST
  if (ip == inet_addr("127.0.0.1")) return true;
#endif
  return ip == inet_addr("192.168.4.1");
}

static bool read_json(httpd_req_t *r, JsonReader &j) {
  char b[256];
  if (r->content_len > 262144) return false;
  for (size_t left = r->content_len; left;) {
    const int n = httpd_req_recv(r, b, min(left, sizeof(b)));
    if (n <= 0) return false;
    j.feed(b, n);
    left -= n;
  }
  return j.ok();
}

static esp_err_t get_page(httpd_req_t *r) {
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(r, "Cache-Control", "no-cache");
  return httpd_resp_send(r, (const char *)PAGE, sizeof(PAGE));
}

static esp_err_t get_status(httpd_req_t *r) {
  char b[450], name[80];
  wifi_ap_record_t ap;
  const bool a = from_ap(r);
  const int rssi = connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
  json_escape(name, sizeof(name), ssid, strlen(ssid));
  const char *st = connected ? "online" : trying ? "joining" : fail_reason ? "failed" : "none";
  const uint8_t f = fail_reason;
  const esp_reset_reason_t why = esp_reset_reason();
  const bool wrong = f == WIFI_REASON_AUTH_FAIL || f == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || f == WIFI_REASON_HANDSHAKE_TIMEOUT;
  snprintf(b, sizeof(b),
           "{\"setup\":%s,\"wifi\":\"%s\",\"reason\":\"%s\",\"ssid\":\"%s\",\"ip\":\"" IPSTR "\",\"rssi\":%d,\"heap\":%u,"
           "\"context\":%d,\"model_bytes\":%u,\"tok_s\":%.1f,\"uptime\":%lu,\"waiting\":%u,\"screen\":%s,\"start\":\"%s\"}",
           a ? "true" : "false", st, wrong ? "password" : f == WIFI_REASON_NO_AP_FOUND ? "not_found" : f ? "other" : "", name,
           IP2STR((const esp_ip4_addr_t *)&sta_ip), rssi, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), board.context,
           board.model_bytes, board.tok_s, (unsigned long)(millis() / 1000), (unsigned)uxQueueMessagesWaiting(jobs), screen_address() ? "true" : "false",
           why == ESP_RST_POWERON ? "power" : why == ESP_RST_BROWNOUT ? "brownout" : why == ESP_RST_SW ? "restart" : "crash");  // brownout: просело питание
  httpd_resp_set_type(r, "application/json");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_sendstr(r, b);
}

static esp_err_t get_networks(httpd_req_t *r) {
  if (!from_ap(r)) return error(r, "403 Forbidden", "only from the board's own network");
  if (esp_wifi_scan_start(nullptr, true) != ESP_OK) return error(r, "503 Service Unavailable", "scan failed");
  uint16_t n = 12;
  wifi_ap_record_t *list = (wifi_ap_record_t *)calloc(n, sizeof(*list));
  if (!list) { esp_wifi_clear_ap_list(); return error(r, "503 Service Unavailable", "no memory"); }
  esp_wifi_scan_get_ap_records(&n, list);
  httpd_resp_set_type(r, "application/json");
  httpd_resp_sendstr_chunk(r, "[");
  bool first = true;
  for (int i = 0; i < n; i++) {
    bool seen = !list[i].ssid[0];
    for (int k = 0; k < i; k++) if (!strcmp((char *)list[k].ssid, (char *)list[i].ssid)) seen = true;
    if (seen) continue;
    char s[80], b[140];
    json_escape(s, sizeof(s), (char *)list[i].ssid, strlen((char *)list[i].ssid));
    snprintf(b, sizeof(b), "%s{\"ssid\":\"%s\",\"rssi\":%d,\"open\":%s}", first ? "" : ",", s, list[i].rssi,
             list[i].authmode == WIFI_AUTH_OPEN ? "true" : "false");
    httpd_resp_sendstr_chunk(r, b);
    first = false;
  }
  free(list);
  httpd_resp_sendstr_chunk(r, "]");
  return httpd_resp_sendstr_chunk(r, nullptr);
}

static esp_err_t post_wifi(httpd_req_t *r) {
  if (!from_ap(r)) return error(r, "403 Forbidden", "only from the board's own network");
  WifiRequest *w = new (std::nothrow) WifiRequest;
  if (!w) return error(r, "503 Service Unavailable", "no memory");
  const size_t pl = read_json(r, *w) && w->valid && w->ssid[0] ? strlen(w->password) : 1;
  const bool ok = pl == 0 || pl >= 8;
  if (ok) {
    esp_wifi_disconnect();
    connected = false; ap_off_at = 0; fail_reason = 0;
    strcpy(ssid, w->ssid); strcpy(pass, w->password);
    trying = true;
    retry_at = 0;
    join();
  }
  delete w;
  if (!ok) return error(r, "400 Bad Request", "need ssid and a password of 8+ characters");
  httpd_resp_set_type(r, "application/json");
  return httpd_resp_sendstr(r, "{}");
}

static esp_err_t get_models(httpd_req_t *r) {
  httpd_resp_set_type(r, "application/json");
  return httpd_resp_sendstr(r, "{\"object\":\"list\",\"data\":[{\"id\":\"domovoy\",\"object\":\"model\",\"created\":0,\"owned_by\":\"esp32\"}]}");
}

static esp_err_t post_chat(httpd_req_t *r) {
  ChatRequest *c = new (std::nothrow) ChatRequest;
  WebJob *j = (WebJob *)malloc(sizeof(WebJob));
  const char *status = nullptr, *why = nullptr;
  if (!c || !j) { status = "503 Service Unavailable"; why = "no memory"; }
  else if (!read_json(r, *c)) { status = "400 Bad Request"; why = "bad JSON"; }
  else if (c->too_long) { status = "400 Bad Request"; why = "question is too long"; }
  else if (!c->question[0]) { status = "400 Bad Request"; why = "no user message"; }
  else {
    strcpy(j->question, c->question);
    j->history = c->history;
    j->temperature = c->temperature >= 0 ? min(c->temperature, 2.0f) : 0.5f;
    j->stream = c->stream;
    if (httpd_req_async_handler_begin(r, &j->req) != ESP_OK) { status = "503 Service Unavailable"; why = "no memory"; }
    else if (xQueueSend(jobs, &j, 0) == pdTRUE) j = nullptr;
    else { httpd_req_async_handler_complete(j->req); status = "503 Service Unavailable"; why = "busy, try again"; }
  }
  delete c;
  free(j);
  return why ? error(r, status, why) : ESP_OK;
}

static esp_err_t not_found(httpd_req_t *r, httpd_err_code_t) {
  if (!from_ap(r)) return error(r, "404 Not Found", "no such page");
  httpd_resp_set_status(r, "302 Found");  // проверка интернета на телефоне приводит сюда и открывает страницу
  httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
  return httpd_resp_send(r, nullptr, 0);
}

bool web_server_begin() {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.stack_size = 5120;
  c.max_open_sockets = 7;
  c.lru_purge_enable = true;
  c.max_uri_handlers = 7;
  if (httpd_start(&server, &c) != ESP_OK) return false;
  const httpd_uri_t u[] = {
      {"/", HTTP_GET, get_page, nullptr},           {"/api/status", HTTP_GET, get_status, nullptr},
      {"/api/networks", HTTP_GET, get_networks, nullptr}, {"/api/wifi", HTTP_POST, post_wifi, nullptr},
      {"/v1/models", HTTP_GET, get_models, nullptr}, {"/v1/chat/completions", HTTP_POST, post_chat, nullptr}};
  for (auto &x : u) httpd_register_uri_handler(server, &x);
  httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, not_found);
  return xTaskCreatePinnedToCore(names_task, "names", 2560, nullptr, 4, nullptr, 0) == pdPASS;
}

WebJob *web_next_job() {
  WebJob *j;
  return xQueueReceive(jobs, &j, 0) == pdTRUE ? j : nullptr;
}

// ---------- ответ в формате OpenAI ----------

static unsigned next_id;

WebReply::WebReply(WebJob *j) : j_(j), id_(++next_id) {}

WebReply::~WebReply() {
  httpd_req_async_handler_complete(j_->req);
  free(j_);
}

bool WebReply::send(const char *s, int n) {
  if (httpd_resp_send_chunk(j_->req, s, n < 0 ? strlen(s) : n) == ESP_OK) return true;
  httpd_sess_trigger_close(server, httpd_req_to_sockfd(j_->req));
  return false;
}

void WebReply::tooLong() { error(j_->req, "400 Bad Request", "question is too long"); }

bool WebReply::start() {
  if (!j_->stream) { httpd_resp_set_type(j_->req, "application/json"); return true; }
  httpd_resp_set_type(j_->req, "text/event-stream");
  httpd_resp_set_hdr(j_->req, "Cache-Control", "no-cache");
  return chunk("", 0);
}

bool WebReply::chunk(const char *s, int n) {
  char t[160], b[360];
  json_escape(t, sizeof(t), s, n);
  snprintf(b, sizeof(b),
           "data: {\"id\":\"domovoy-%u\",\"object\":\"chat.completion.chunk\",\"created\":0,\"model\":\"domovoy\","
           "\"choices\":[{\"index\":0,\"delta\":{%s\"content\":\"%s\"},\"finish_reason\":null}]}\n\n",
           id_, n ? "" : "\"role\":\"assistant\",", t);
  return send(b);
}

// Токен может кончиться посреди буквы UTF-8: такой хвост ждёт следующего токена.
bool WebReply::text(const char *s, int n) {
  if (!j_->stream) { all_.concat(s, n); return true; }
  String t;
  t.concat(hold_, held_);
  t.concat(s, n);
  int end = t.length(), i = end - 1;
  while (i >= 0 && end - i < 4 && ((uint8_t)t[i] & 0xC0) == 0x80) i--;
  if (i >= 0) {
    const uint8_t c = t[i];
    const int need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (end - i < need) end = i;
  }
  held_ = t.length() - end;
  memcpy(hold_, t.c_str() + end, held_);
  return end ? chunk(t.c_str(), end) : true;
}

void WebReply::finish(int prompt, int made, bool cut, unsigned read_ms, float tok_s) {
  char b[420];
  const char *why = cut ? "length" : "stop";
  char tail[200];
  snprintf(tail, sizeof(tail),
           "\"usage\":{\"prompt_tokens\":%d,\"completion_tokens\":%d,\"total_tokens\":%d},"
           "\"timings\":{\"prompt_ms\":%u,\"predicted_per_second\":%.2f}}",
           prompt, made, prompt + made, read_ms, tok_s);
  if (j_->stream) {
    snprintf(b, sizeof(b),
             "data: {\"id\":\"domovoy-%u\",\"object\":\"chat.completion.chunk\",\"created\":0,\"model\":\"domovoy\","
             "\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"%s\"}],%s\n\n", id_, why, tail);
    if (!send(b) || !send("data: [DONE]\n\n")) return;
  } else {
    snprintf(b, sizeof(b),
             "{\"id\":\"domovoy-%u\",\"object\":\"chat.completion\",\"created\":0,\"model\":\"domovoy\","
             "\"choices\":[{\"index\":0,\"finish_reason\":\"%s\",\"message\":{\"role\":\"assistant\",\"content\":\"", id_, why);
    if (!send(b)) return;
    for (unsigned i = 0, k; i < all_.length(); i += k) {
      k = min(60u, all_.length() - i);
      while (k > 1 && ((uint8_t)all_[i + k] & 0xC0) == 0x80) k--;  // не режем букву пополам
      const int n = json_escape(b, sizeof(b), all_.c_str() + i, k);
      if (!send(b, n)) return;
    }
    snprintf(b, sizeof(b), "\"}}],%s", tail);
    if (!send(b)) return;
  }
  httpd_resp_send_chunk(j_->req, nullptr, 0);
}

#ifdef SELFTEST
// '~' перед запросом: печатать только итог; '!': бросить соединение после первых данных.
void web_selftest(const char *q, Print &out) {
  const char mode = *q == '~' || *q == '!' ? *q++ : 0;
  char head[16] = "";
  bool finished = false;
  char m[8] = "", path[48] = "", b[260];
  const char *p = strchr(q, ' '), *e = p ? strchrnul(p + 1, ' ') : nullptr;
  if (!p || p - q > 7 || e - p > 47) return;
  memcpy(m, q, p - q);
  memcpy(path, p + 1, e - p - 1);
  const char *body = *e ? e + 1 : "";
  const int s = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a = {};
  a.sin_family = AF_INET; a.sin_port = htons(80); a.sin_addr.s_addr = inet_addr("127.0.0.1");
  if (connect(s, (sockaddr *)&a, sizeof(a))) out.printf("connect failed, errno %d, min heap\n", errno);
  else {
    int n = snprintf(b, sizeof(b), "%s %s HTTP/1.1\r\nHost: guppy\r\nConnection: close\r\nContent-Length: %u\r\n\r\n", m, path, (unsigned)strlen(body));
    ::send(s, b, n, 0);
    ::send(s, body, strlen(body), 0);
    timeval t = {40, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t));
    int total = 0;
    const uint32_t t0 = millis();
    while (!(total > 40 && strstr(b, "\r\n0\r\n\r\n")) && (n = recv(s, b, sizeof(b) - 1, 0)) > 0) {
      b[n] = 0;
      if (!total) { memcpy(head, b, 12); t.tv_sec = 6; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t)); }
      total += n;
      if (strstr(b, "[DONE]")) finished = true;
      if (mode == '!') break;
      if (mode) continue;
      if (strcmp(path, "/")) out.print(b);
      else if (total == n) out.println(b);
    }
    static SemaphoreHandle_t one = xSemaphoreCreateMutex();
    xSemaphoreTake(one, portMAX_DELAY);
    out.printf("\n<%s %s, %d bytes, %lu ms, min heap %u>\n", head, finished ? "DONE" : "-", total, (unsigned long)(millis() - t0), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
    xSemaphoreGive(one);
  }
  close(s);
}
#endif
