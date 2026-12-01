#include "link_manager.h"

#include <WiFi.h>
#include <WiFiUdp.h>
#include <string.h>

#include "acq_task.h"
#include "app_config.h"
#include "battery_manager.h"
#include "config_store.h"
#include "fault_manager.h"
#include "imu_manager.h"
#include "led_manager.h"
#include "log_hub.h"
#include "protocol.h"
#include "system_state.h"
#include "wifi_manager.h"

namespace {
struct TcpClient {
    WiFiClient client;
    uint32_t lastRxMs;
    bool subscribed;
    bool used;
};

LinkStats g_stats;
LinkMode g_mode = LinkMode::Off;
DeviceConfig g_cfg;
uint8_t g_cfgRevision = 0;
WiFiUDP g_udp;
WiFiServer* g_tcpServer = nullptr;
TcpClient g_clients[MAX_TCP_CLIENTS];
uint32_t g_lastSendMs = 0;
uint32_t g_lastSeq = 0;

uint32_t g_udpSubscribeUntil = 0;
uint32_t g_udpTargetIp = 0;
uint16_t g_udpTargetPort = 0;
uint32_t g_failSinceAlarm = 0;
bool g_alarm = false;
uint32_t g_discoverUntil = 0;
uint32_t g_lastDiscoverMs = 0;
uint8_t g_discoverCount = 0;
TaskHandle_t g_linkTask = nullptr;
bool g_running = false;

struct EventItem {
    EventCode ev;
    uint16_t code;
    uint32_t msgId;
    uint32_t createdMs;
};
QueueHandle_t g_eventQueue = nullptr;
uint32_t g_msgCounter = 0;

portMUX_TYPE g_linkMux = portMUX_INITIALIZER_UNLOCKED;

bool sendRawUdp(const uint8_t* data, size_t len) {
    if (g_udpTargetIp == 0 || g_udpTargetPort == 0) return false;
    uint8_t ip[4];
    ipToBytes(g_udpTargetIp, ip);
    if (!g_udp.beginPacket(IPAddress(ip[0], ip[1], ip[2], ip[3]), g_udpTargetPort)) {
        return false;
    }
    g_udp.write(data, len);
    return g_udp.endPacket() == 1;
}

void sendRawTcp(TcpClient& c, const uint8_t* data, size_t len) {
    if (!c.client.connected()) return;
    if (c.client.availableForWrite() < (int)len) {
        g_stats.drop++;
        return;
    }
    c.client.write(data, len);
}

void sendToAllTcp(const uint8_t* data, size_t len) {
    for (auto& c : g_clients) {
        if (c.used && c.client.connected()) {
            sendRawTcp(c, data, len);
        }
    }
}

void sendTelemetry() {
    AttitudeFrame frame;
    if (!acqCopyLatest(frame)) return;
    if (frame.seq == g_lastSeq) return;

    uint32_t gap = frame.seq - g_lastSeq;
    if (gap > 1 && g_lastSeq != 0) {
        g_stats.drop += (gap - 1);
    }
    g_lastSeq = frame.seq;

    BatterySnapshot bat = batSnapshot();
    NetStatus net = wifiStatus();
    uint8_t buf[PROTO_JSON_CAP];
    size_t len = 0;

    if (g_cfg.protocol == Protocol::Json) {
        len = protoEncodeJsonTelemetry(frame, net, bat, g_stats, (char*)buf, sizeof(buf));
    } else {
        len = protoEncodeBinTelemetry(frame, bat, buf, sizeof(buf));
    }
    if (len == 0) return;

    bool ok = false;
    if (g_mode == LinkMode::Udp) {
        ok = sendRawUdp(buf, len);
    } else if (g_mode == LinkMode::Tcp) {
        sendToAllTcp(buf, len);
        ok = true;
    }
    if (ok) {
        g_stats.ok++;
        g_failSinceAlarm = 0;
        if (g_alarm) {
            g_alarm = false;
            faultClear(FaultCode::LinkFail);
            ledSetLinkAlarm(false);
            LOG_I("LINK", "link recovered");
        }
    } else {
        g_stats.fail++;
        if (g_mode == LinkMode::Udp) {
            g_failSinceAlarm++;
            if (g_failSinceAlarm >= 10 && !g_alarm) {
                g_alarm = true;
                faultRaise(FaultCode::LinkFail, FaultLevel::Warning, "udp send");
                ledSetLinkAlarm(true);
                LOG_W("LINK", "udp link alarm after 10 failures");
            }
        }
    }
}

void sendEvents() {
    if (g_eventQueue == nullptr) return;
    EventItem ev;
    while (xQueueReceive(g_eventQueue, &ev, 0) == pdTRUE) {
        uint8_t buf[PROTO_JSON_CAP];
        size_t len = 0;
        if (g_cfg.protocol == Protocol::Json) {
            len = protoEncodeEvent(ev.ev, ev.msgId, ev.code, (char*)buf, sizeof(buf));
        } else {
            len = protoEncodeBinEvent(ev.ev, ev.msgId, ev.code, buf, sizeof(buf));
        }
        if (len == 0) continue;
        if (g_mode == LinkMode::Udp) {
            sendRawUdp(buf, len);
        } else if (g_mode == LinkMode::Tcp) {
            sendToAllTcp(buf, len);
        }
    }
}

int32_t cmdValue(int32_t v) {
    return v;
}

void sendControlAck(IPAddress ip, uint16_t port, uint8_t cmd, uint32_t msgId, uint16_t code,
                    int32_t value) {
    uint8_t ack[24];
    size_t len = protoEncodeControlAck(cmd, msgId, code, value, ack, sizeof(ack));
    if (len == 0) return;
    if (g_mode == LinkMode::Udp) {
        g_udp.beginPacket(ip, port);
        g_udp.write(ack, len);
        g_udp.endPacket();
    } else if (g_mode == LinkMode::Tcp) {
        sendToAllTcp(ack, len);
    }
}

void handleControl(const ParsedFrame& f, IPAddress ip, uint16_t port) {
    uint16_t code = 0;
    int32_t value = 0;
    bool authorized = true;

    switch (f.cmd) {
        case 0x01:  // set_rate
            if (f.arg0 < 1 || f.arg0 > 100) {
                code = 1;
            } else if (!configApplyRate((uint16_t)f.arg0)) {
                code = 5;
            } else {
                value = f.arg0;
            }
            break;
        case 0x02:  // set_proto
            if (f.arg0 != 0 && f.arg0 != 1) {
                code = 1;
            } else if (!configApplyProtocol(f.arg0 == 0 ? Protocol::Json : Protocol::Bin)) {
                code = 5;
            } else {
                value = f.arg0;
            }
            break;
        case 0x03:  // link on/off
            if (!configApplyLink(f.arg0 != 0)) code = 5;
            else value = f.arg0;
            break;
        case 0x04: {  // cal save
            bool ok = false;
            if (!imuRequestMaintenance(ImuMaintenance::SaveCal, 3000, &ok)) {
                code = 5;
            } else {
                value = ok ? 1 : 0;
            }
            break;
        }
        case 0x05:  // reboot
            if ((uint32_t)f.arg0 != 0x434F4E46UL) {
                code = 3;
            } else {
                systemRequestReboot();
            }
            break;
        case 0x06: {  // status req
            StatusSnapshot st;
            systemBuildStatus(st);
            uint8_t buf[PROTO_JSON_CAP * 2];
            size_t len = protoEncodeJsonStatus(st, (char*)buf, sizeof(buf));
            if (len > 0) {
                if (g_mode == LinkMode::Udp) {
                    g_udp.beginPacket(ip, port);
                    g_udp.write(buf, len);
                    g_udp.endPacket();
                } else {
                    sendToAllTcp(buf, len);
                }
            }
            break;
        }
        case 0x07:  // set_udp ip(u32) port
            if (f.arg1 <= 0 || f.arg1 > 65535) {
                code = 1;
            } else if (!configApplyUdp((uint32_t)f.arg0, (uint16_t)f.arg1)) {
                code = 5;
            } else {
                value = f.arg1;
            }
            break;
        case 0x08:  // set_tcp port
            if (f.arg0 < 0 || f.arg0 > 65535) {
                code = 1;
            } else if (!configApplyTcp((uint16_t)f.arg0)) {
                code = 5;
            } else {
                value = f.arg0;
            }
            break;
        case 0x09: {  // imu reinit
            bool ok = false;
            if (!imuRequestMaintenance(ImuMaintenance::Reinit, 3000, &ok)) code = 5;
            else value = ok ? 1 : 0;
            break;
        }
        case 0x0A: {  // led_test packed rgb
            uint32_t rgb = (uint32_t)f.arg0;
            ledSetManual((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF,
                         (uint32_t)f.arg1);
            value = 1;
            break;
        }
        default:
            code = 1;
            break;
    }

    if (!authorized) code = 2;
    sendControlAck(ip, port, f.cmd, f.msg_id, code, cmdValue(value));
}

void handleUdpInput() {
    int packetSize = g_udp.parsePacket();
    if (packetSize <= 0) return;

    uint8_t buf[PROTO_JSON_CAP * 2];
    int len = g_udp.read(buf, sizeof(buf));
    if (len <= 0) return;

    ParsedFrame f;
    if (!protoDecode(buf, (size_t)len, f)) {
        g_stats.parse_err++;
        return;
    }

    IPAddress remote = g_udp.remoteIP();
    uint16_t remotePort = g_udp.remotePort();

    if (f.type == FrameType::SubscribeReq) {
        uint8_t ipb[4] = {remote[0], remote[1], remote[2], remote[3]};
        g_udpTargetIp = ipFromBytes(ipb[0], ipb[1], ipb[2], ipb[3]);
        g_udpTargetPort = remotePort;
        g_udpSubscribeUntil = millis() + UDP_SUBSCRIBE_TTL_MS;
        uint8_t ack[24];
        size_t rlen = protoEncodeSubscribeAck(f.msg_id, f.rate ? f.rate : g_cfg.report_rate_hz,
                                              0, ack, sizeof(ack));
        if (rlen > 0) {
            g_udp.beginPacket(remote, remotePort);
            g_udp.write(ack, rlen);
            g_udp.endPacket();
        }
        LOG_I("LINK", "udp subscribe from %s:%u rate=%u", remote.toString().c_str(),
              (unsigned)remotePort, (unsigned)f.rate);
        return;
    }

    if (f.type == FrameType::Control) {
        handleControl(f, remote, remotePort);
        return;
    }
    if (f.type == FrameType::DiscoverAck) {
        uint8_t ipb[4] = {remote[0], remote[1], remote[2], remote[3]};
        uint32_t ip = ipFromBytes(ipb[0], ipb[1], ipb[2], ipb[3]);
        uint16_t port = f.rate;
        if (port != 0) {
            g_udpTargetIp = ip;
            g_udpTargetPort = port;
            g_discoverUntil = 0;
            LOG_I("LINK", "discover ack from %s:%u", remote.toString().c_str(),
                  (unsigned)port);
        }
        return;
    }
    if (f.type == FrameType::Heartbeat) {
        return;
    }
}

void handleTcpInput() {
    if (g_tcpServer == nullptr) return;

    WiFiClient incoming = g_tcpServer->available();
    if (incoming) {
        int slot = -1;
        for (int i = 0; i < MAX_TCP_CLIENTS; ++i) {
            if (!g_clients[i].used) {
                slot = i;
                break;
            }
        }
        if (slot >= 0) {
            g_clients[slot].client = incoming;
            g_clients[slot].lastRxMs = millis();
            g_clients[slot].subscribed = false;
            g_clients[slot].used = true;
            g_clients[slot].client.setNoDelay(true);
            g_stats.clients++;
            uint8_t ack[24];
            size_t len = protoEncodeControlAck(0x06, 0, 0, g_cfg.report_rate_hz, ack,
                                               sizeof(ack));
            if (len > 0) g_clients[slot].client.write(ack, len);
            LOG_I("LINK", "tcp client connected (%d/%d)", (int)g_stats.clients,
                  MAX_TCP_CLIENTS);
        } else {
            uint8_t ack[24];
            size_t len = protoEncodeControlAck(0x06, 0, 6, 0, ack, sizeof(ack));
            if (len > 0) incoming.write(ack, len);
            incoming.stop();
            LOG_W("LINK", "tcp client rejected: full");
        }
    }

    uint32_t now = millis();
    for (auto& c : g_clients) {
        if (!c.used) continue;
        if (!c.client.connected()) {
            c.client.stop();
            c.used = false;
            if (g_stats.clients > 0) g_stats.clients--;
            strncpy(g_stats.last_close_reason, "peer_reset",
                    sizeof(g_stats.last_close_reason) - 1);
            continue;
        }
        while (c.client.available() > 0) {
            uint8_t buf[PROTO_JSON_CAP * 2];
            int len = c.client.read(buf, sizeof(buf));
            if (len <= 0) break;
            c.lastRxMs = now;
            ParsedFrame f;
            if (!protoDecode(buf, (size_t)len, f)) {
                g_stats.parse_err++;
                continue;
            }
            if (f.type == FrameType::SubscribeReq) {
                c.subscribed = true;
                uint8_t ack[24];
                size_t rlen = protoEncodeSubscribeAck(
                    f.msg_id, f.rate ? f.rate : g_cfg.report_rate_hz, 0, ack, sizeof(ack));
                if (rlen > 0) c.client.write(ack, rlen);
                continue;
            }
            if (f.type == FrameType::Control) {
                if (!c.subscribed) {
                    uint8_t ack[24];
                    size_t rlen =
                        protoEncodeControlAck(f.cmd, f.msg_id, 2, 0, ack, sizeof(ack));
                    if (rlen > 0) c.client.write(ack, rlen);
                    continue;
                }
                uint16_t code = 0;
                int32_t value = 0;
                switch (f.cmd) {
                    case 0x01:
                        if (f.arg0 < 1 || f.arg0 > 100) code = 1;
                        else if (!configApplyRate((uint16_t)f.arg0)) code = 5;
                        else value = f.arg0;
                        break;
                    case 0x02:
                        if (f.arg0 != 0 && f.arg0 != 1) code = 1;
                        else if (!configApplyProtocol(f.arg0 == 0 ? Protocol::Json
                                                                  : Protocol::Bin))
                            code = 5;
                        else value = f.arg0;
                        break;
                    case 0x03:
                        if (!configApplyLink(f.arg0 != 0)) code = 5;
                        else value = f.arg0;
                        break;
                    case 0x04: {
                        bool ok = false;
                        imuRequestMaintenance(ImuMaintenance::SaveCal, 3000, &ok);
                        value = ok ? 1 : 0;
                        break;
                    }
                    case 0x05:
                        if ((uint32_t)f.arg0 != 0x434F4E46UL) code = 3;
                        else systemRequestReboot();
                        break;
                    case 0x06: {
                        StatusSnapshot st;
                        systemBuildStatus(st);
                        uint8_t sbuf[PROTO_JSON_CAP * 2];
                        size_t slen = protoEncodeJsonStatus(st, (char*)sbuf, sizeof(sbuf));
                        if (slen > 0) c.client.write(sbuf, slen);
                        break;
                    }
                    case 0x09: {
                        bool ok = false;
                        imuRequestMaintenance(ImuMaintenance::Reinit, 3000, &ok);
                        value = ok ? 1 : 0;
                        break;
                    }
                    default:
                        code = 1;
                        break;
                }
                uint8_t ack[24];
                size_t rlen =
                    protoEncodeControlAck(f.cmd, f.msg_id, code, value, ack, sizeof(ack));
                if (rlen > 0) c.client.write(ack, rlen);
            }
        }
        if ((now - c.lastRxMs) >= TCP_IDLE_TIMEOUT_MS) {
            c.client.stop();
            c.used = false;
            if (g_stats.clients > 0) g_stats.clients--;
            strncpy(g_stats.last_close_reason, "idle_timeout",
                    sizeof(g_stats.last_close_reason) - 1);
            LOG_W("LINK", "tcp client idle timeout");
        }
    }
}

void reconfigure() {
    DeviceConfig cfg = configSnapshot();
    if (cfg.report_rate_hz == 0) cfg.report_rate_hz = CFG_DEFAULT_RATE_HZ;
    g_cfg = cfg;

    LinkMode want = LinkMode::Off;
    if (cfg.udp_ip != 0 && cfg.udp_port != 0) {
        want = LinkMode::Udp;
    } else if (cfg.tcp_port != 0) {
        want = LinkMode::Tcp;
    }

    if (!cfg.link_enabled) want = LinkMode::Off;

    if (want != g_mode) {
        if (g_tcpServer != nullptr) {
            g_tcpServer->end();
            delete g_tcpServer;
            g_tcpServer = nullptr;
        }
        for (auto& c : g_clients) {
            if (c.used) {
                c.client.stop();
                c.used = false;
            }
        }
        g_stats.clients = 0;
        g_mode = want;

        if (g_mode == LinkMode::Udp) {
            g_udp.stop();
            g_udp.begin(cfg.udp_port);
            g_udpTargetIp = cfg.udp_ip;
            g_udpTargetPort = cfg.udp_port;
            LOG_I("LINK", "udp mode target=%u.%u.%u.%u:%u",
                  (unsigned)((cfg.udp_ip >> 0) & 0xFF), (unsigned)((cfg.udp_ip >> 8) & 0xFF),
                  (unsigned)((cfg.udp_ip >> 16) & 0xFF),
                  (unsigned)((cfg.udp_ip >> 24) & 0xFF), cfg.udp_port);
        } else if (g_mode == LinkMode::Tcp) {
            g_tcpServer = new WiFiServer(cfg.tcp_port);
            g_tcpServer->begin();
            g_tcpServer->setNoDelay(true);
            LOG_I("LINK", "tcp listen port=%u", cfg.tcp_port);
        } else {
            g_udp.stop();
            LOG_I("LINK", "link off");
        }
    } else if (g_mode == LinkMode::Udp) {
        if (cfg.udp_ip != 0) {
            g_udpTargetIp = cfg.udp_ip;
            g_udpTargetPort = cfg.udp_port;
        }
    }

    g_stats.mode = g_mode;
    g_stats.protocol = cfg.protocol;
    g_stats.rate_hz = cfg.report_rate_hz;
    g_stats.target_ip = g_mode == LinkMode::Udp ? g_udpTargetIp : 0;
    g_stats.target_port =
        g_mode == LinkMode::Udp ? g_udpTargetPort : (g_mode == LinkMode::Tcp ? cfg.tcp_port : 0);
}

void linkLoop(void* arg) {
    (void)arg;
    TickType_t last = xTaskGetTickCount();

    for (;;) {
        if (g_cfgRevision != configRevision()) {
            g_cfgRevision = configRevision();
            reconfigure();
        }

        if (wifiIsOnline()) {
            uint32_t now = millis();

            if (g_mode == LinkMode::Udp) {
                handleUdpInput();
                uint32_t period = 1000UL / (g_cfg.report_rate_hz == 0 ? 50 : g_cfg.report_rate_hz);
                if ((now - g_lastSendMs) >= period) {
                    g_lastSendMs = now;
                    sendTelemetry();
                }
                if (g_discoverUntil != 0) {
                    if ((int32_t)(g_discoverUntil - now) <= 0) {
                        g_discoverUntil = 0;
                    } else if ((now - g_lastDiscoverMs) >= 2000UL) {
                        g_lastDiscoverMs = now;
                        uint8_t disc[16];
                        size_t dlen = protoEncodeDiscover(disc, sizeof(disc));
                        if (dlen > 0) {
                            g_udp.beginPacket(IPAddress(255, 255, 255, 255), TCP_DEFAULT_PORT);
                            g_udp.write(disc, dlen);
                            g_udp.endPacket();
                            g_discoverCount++;
                        }
                    }
                }
                if (g_udpSubscribeUntil != 0 && now > g_udpSubscribeUntil) {
                    g_udpSubscribeUntil = 0;
                    g_udpTargetIp = g_cfg.udp_ip;
                    g_udpTargetPort = g_cfg.udp_port;
                    LOG_I("LINK", "udp subscription expired, fallback to config target");
                }
            } else if (g_mode == LinkMode::Tcp) {
                handleTcpInput();
                uint32_t period = 1000UL / (g_cfg.report_rate_hz == 0 ? 50 : g_cfg.report_rate_hz);
                if ((now - g_lastSendMs) >= period) {
                    g_lastSendMs = now;
                    sendTelemetry();
                }
            }
            sendEvents();
        } else {
            g_lastSendMs = millis();
        }

        vTaskDelayUntil(&last, pdMS_TO_TICKS(LINK_PERIOD_MS));
    }
}
}  // namespace

void linkBegin(const DeviceConfig& cfg) {
    g_cfg = cfg;
    g_cfgRevision = configRevision();
    g_stats.mode = LinkMode::Off;
    g_stats.protocol = cfg.protocol;
    g_stats.rate_hz = cfg.report_rate_hz;
    if (g_eventQueue == nullptr) {
        g_eventQueue = xQueueCreate(EVENT_QUEUE_DEPTH, sizeof(EventItem));
    }
    reconfigure();
    if (!g_running) {
        g_running = true;
        xTaskCreatePinnedToCore(linkLoop, "linkTask", 6144, nullptr, 4, &g_linkTask, 0);
    }
}

void linkApplyConfig(const DeviceConfig& cfg) {
    (void)cfg;
    g_cfgRevision = configRevision() + 1;
}

void linkSetEnabled(bool enabled) {
    configApplyLink(enabled);
}

LinkStats linkStats() {
    portENTER_CRITICAL(&g_linkMux);
    LinkStats s = g_stats;
    portEXIT_CRITICAL(&g_linkMux);
    return s;
}

bool linkIsAlarm() {
    return g_alarm;
}

bool linkSendEvent(EventCode ev, uint16_t code) {
    if (g_eventQueue == nullptr) return false;
    EventItem item;
    item.ev = ev;
    item.code = code;
    item.msgId = ++g_msgCounter;
    item.createdMs = millis();
    return xQueueSend(g_eventQueue, &item, 0) == pdTRUE;
}

uint8_t linkClientCount() {
    return g_stats.clients;
}

void linkStop() {
    if (g_tcpServer != nullptr) {
        g_tcpServer->end();
        delete g_tcpServer;
        g_tcpServer = nullptr;
    }
    for (auto& c : g_clients) {
        if (c.used) {
            c.client.stop();
            c.used = false;
        }
    }
    g_stats.clients = 0;
    g_udp.stop();
    g_mode = LinkMode::Off;
}

void linkRequestDiscover() {
    g_discoverUntil = millis() + 10000UL;
    g_discoverCount = 0;
    g_lastDiscoverMs = 0;
}