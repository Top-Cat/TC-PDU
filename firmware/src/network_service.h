#ifndef NETWORK_SERVICE_H
#define NETWORK_SERVICE_H

#include <soc/soc_caps.h>
#include <Network.h>
#include <ETH.h>
#include <WiFiUdp.h>
#include <WebServer.h>

#if SOC_WIFI_SUPPORTED
#include <WiFi.h>
#define ETH_CLK_MODE ETH_CLOCK_GPIO0_IN
#define ETH_POWER_PIN 16
#define ETH_TYPE ETH_PHY_LAN8720
#define ETH_MDC_PIN 23
#define ETH_MDIO_PIN 18
#else
#define ETH_CLK_MODE EMAC_CLK_EXT_IN
#define ETH_POWER_PIN 51
#define ETH_TYPE ETH_PHY_IP101
#define ETH_MDC_PIN 31
#define ETH_MDIO_PIN 52
#endif

#define RETRY_WIFI 2 * 60 * 1000 * 1000 // 2 mins
#define ETH_ADDR 1

extern WiFiUDP udpClient;

struct NetworkState {
  bool connected;
  String mac;
  String ip;
  String dns;
  String subnet;
  String gateway;
};

struct WifiState : NetworkState {
  float rssi;
};

struct EthState : NetworkState {
  bool fullDuplex;
  uint8_t linkSpeed;
};

class NetworkService {
  public:
    static void setupTask();
    static void ethEventStatic(arduino_event_id_t event);

    void task();
    void ethEvent(arduino_event_id_t event);
    bool setupComplete;
    bool isConnected();

    WifiState wifiState() const;
    EthState ethState() const;
    bool hasTime() const;
    String getFormattedTime() const;
    time_t getEpochTime() const;
    uint64_t getEpochMs() const;
    uint16_t getOffset() const;
    String getMac() const;

    void reconfigureWifi();
  private:
    static constexpr const char* APssid = "PDU-SETUP";
    static constexpr const char* APpass = "123456789";

    bool wifiReconfigured = false;
    bool ap = false;
    bool wifi = false;
    bool eth = false;

    bool wifiConnected = false;
    bool ethConnected = false;
    uint64_t nextWifi = 0;

    uint8_t ethmac[6] = {0,0,0,0,0,0};
    uint8_t wifimac[6] = {0,0,0,0,0,0};

    void setupWifi();
    void setupETH();
    void setupAP();
};

extern NetworkService network;

#endif
