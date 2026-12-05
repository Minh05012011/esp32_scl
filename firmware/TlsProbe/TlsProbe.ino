// Probe: kiem tra TCP thuong va TLS tren board, in ro loi.
// Mo http://<ip>/ de chay lai va xem ket qua.
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include "esp_heap_caps.h"

static const char *SSID = "NAM MINH";
static const char *PASS = "05012011";
WebServer srv(80);
String g_res = "(chua chay)";

static String tcpTest(const char *host) {
  WiFiClient c;
  uint32_t t0 = millis();
  bool ok = c.connect(host, 80, 8000);
  String r = String("TCP ") + host + ": " + (ok ? "ok" : "FAIL") + " in " + String(millis() - t0) + "ms";
  if (ok) {
    c.print(String("GET / HTTP/1.0\r\nHost: ") + host + "\r\n\r\n");
    uint32_t w = millis();
    while (!c.available() && millis() - w < 6000) delay(10);
    r += c.available() ? " +got bytes" : " +no data";
    c.stop();
  }
  return r;
}

static String tlsTest(const char *host, uint32_t hsTimeout) {
  uint32_t heap0 = ESP.getFreeHeap();
  WiFiClientSecure c;
  c.setInsecure();
  c.setHandshakeTimeout(hsTimeout);
  uint32_t t0 = millis();
  bool ok = c.connect(host, 443, 15000);
  char eb[200] = {0};
  if (!ok) c.lastError(eb, sizeof(eb) - 1);
  String r = String("TLS ") + host + " hs=" + String(hsTimeout) + "ms: " + (ok ? "ok" : "FAIL ") + eb;
  r += " in " + String(millis() - t0) + "ms heap " + String(heap0) + "->" + String(ESP.getFreeHeap());
  if (ok) {
    c.print(String("GET / HTTP/1.0\r\nHost: ") + host + "\r\n\r\n");
    uint32_t w = millis();
    while (!c.available() && millis() - w < 8000) delay(10);
    r += c.available() ? " +got bytes" : " +no data";
    c.stop();
  }
  return r;
}

static void runTests() {
  g_res = "";
  g_res += "heap=" + String(ESP.getFreeHeap()) +
           " largest8bit=" + String(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)) +
           " largestInt=" + String(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)) + "\n";
  g_res += tcpTest("example.com") + "\n";
  g_res += tlsTest("example.com", 120000) + "\n";
  g_res += tlsTest("www.google.com", 120000) + "\n";
  g_res += tlsTest("api-v2.soundcloud.com", 120000) + "\n";
  g_res += "heap end=" + String(ESP.getFreeHeap()) + "\n";
  Serial.println(g_res);
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println("\n=== probe ===");
  WiFi.mode(WIFI_STA);
  WiFi.begin(SSID, PASS);
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) delay(500);
  Serial.println(WiFi.status() == WL_CONNECTED ? "STA " + WiFi.localIP().toString() : "STA fail");
  srv.on("/", []() {
    String t = srv.arg("t");
    String r;
    if (t == "tcp")      r = tcpTest("example.com");
    else if (t == "tls") r = tlsTest("example.com", 120000);
    else if (t == "tlsg") r = tlsTest("www.google.com", 120000);
    else if (t == "tlss") r = tlsTest("api-v2.soundcloud.com", 120000);
    else r = "heap=" + String(ESP.getFreeHeap()) +
             " largest8=" + String(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)) +
             " largestInt=" + String(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)) +
             " | ?t=tcp tls tlsg tlss";
    srv.send(200, "text/plain; charset=utf-8", r);
  });
  srv.begin();
  Serial.println("server ok");
}

void loop() { srv.handleClient(); }
