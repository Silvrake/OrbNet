#ifndef ORBNET_MQTT_H
#define ORBNET_MQTT_H

#include "common.h"

typedef void (*orb_mqtt_msg_cb)(void *user, const char *topic,
                                const uint8_t *payload, size_t payload_len,
                                bool retained);

typedef struct {
    char            host[96];
    uint16_t        port;
    char            client_id[48];
    char            will_topic[96];
    uint8_t         will_payload[512];
    size_t          will_len;
    bool            has_will;

    orb_sock_t      sock;
    bool            tcp_connecting;
    bool            mqtt_connected;
    unsigned        attempts, successes, connect_ms;
    uint64_t        last_attempt_ms;
    uint64_t        last_ping_ms;
    uint64_t        last_rx_ms;
    uint16_t        next_pkt_id;

    uint8_t        *rx_buf;
    size_t          rx_len;
    size_t          rx_cap;

    orb_mqtt_msg_cb on_msg;
    void           *cb_user;
} orb_mqtt_client_t;

void orb_mqtt_init(orb_mqtt_client_t *mc, const char *host_port, const char *client_id,
                   orb_mqtt_msg_cb cb, void *user);
void orb_mqtt_set_will(orb_mqtt_client_t *mc, const char *topic,
                       const uint8_t *payload, size_t len);
void orb_mqtt_close(orb_mqtt_client_t *mc);
void orb_mqtt_free(orb_mqtt_client_t *mc);

/* Non-blocking step: connects, reconnects, reads incoming PUBLISH, sends PINGREQ */
/* Returns true if freshly connected on this tick (caller should re-subscribe) */
bool orb_mqtt_step(orb_mqtt_client_t *mc, uint64_t now_ms);

bool orb_mqtt_publish(orb_mqtt_client_t *mc, const char *topic,
                      const uint8_t *payload, size_t payload_len,
                      bool retain);
bool orb_mqtt_subscribe(orb_mqtt_client_t *mc, const char *topic);
bool orb_mqtt_unsubscribe(orb_mqtt_client_t *mc, const char *topic);

/* Lightweight embedded MQTT 3.1.1 broker for deterministic multi-node local tests */
typedef struct orb_mqtt_broker_s orb_mqtt_broker_t;
orb_mqtt_broker_t *orb_mqtt_broker_start(uint16_t port, uint16_t *out_bound_port);
void               orb_mqtt_broker_step(orb_mqtt_broker_t *brk);
void               orb_mqtt_broker_stop(orb_mqtt_broker_t *brk);

#endif /* ORBNET_MQTT_H */
