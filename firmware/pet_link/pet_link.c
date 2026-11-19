#include "pet_link.h"

#include <stdatomic.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mosaico_mag_classifier.h"
#include "mosaico_peer_session.h"

#if !CONFIG_AEROCUB_SIMULATOR
#include "bsp/magnetometer.h"
#endif

enum {
    QUEUE_DEPTH = 8,
    SAMPLE_MS = 50,
    GREET_INTERVAL_MS = 1000,
    RADIO_IDLE_MS = 1000,
    RADIO_RETRY_MS = 2000,
    HELLO = 1,
};

static const char *TAG = "pet_link";
static const mosaico_edge_t edges[] = {
    MOSAICO_EDGE_TOP, MOSAICO_EDGE_RIGHT, MOSAICO_EDGE_BOTTOM, MOSAICO_EDGE_LEFT,
};
static mosaico_peer_session_manager_t sessions;
static uint32_t last_sequence[MOSAICO_PEER_SESSION_EDGE_COUNT];
static atomic_uint events;
static atomic_bool greet_requested;
static QueueHandle_t inbox;
static StaticQueue_t inbox_queue;
static uint8_t inbox_storage[QUEUE_DEPTH * sizeof(mosaico_peer_message_t)];

#if CONFIG_AEROCUB_SIMULATOR
static mosaico_peer_session_manager_t mock_neighbor;
static atomic_uint mock_command;
static uint32_t mock_sequence;
static bool mock_docked;
#else
static mosaico_mag_classifier_t classifier;
static mosaico_mag_presence_tracker_t presence;
static bool radio_on;

static void receive_frame(const uint8_t mac[6], int8_t rssi,
                          const mosaico_peer_message_t *message, void *context)
{
    (void)mac;
    (void)rssi;
    (void)context;
    if (message->type >= MOSAICO_PEER_MSG_CONTACT_CLAIM &&
        message->type <= MOSAICO_PEER_MSG_CONTACT_RELEASE) {
        xQueueSend(inbox, message, 0);
    } else if (message->type == MOSAICO_PEER_MSG_APP_DATA &&
               message->payload_len == 1 && message->payload[0] == HELLO) {
        xQueueSend(inbox, message, 0);
    }
}
#endif

static bool send_frame(const mosaico_peer_session_manager_t *sender,
                       mosaico_peer_message_type_t type, uint64_t target, uint32_t session,
                       mosaico_edge_t local_edge, mosaico_edge_t peer_edge, uint16_t rotation)
{
    const bool greeting = type == MOSAICO_PEER_MSG_APP_DATA;
#if CONFIG_AEROCUB_SIMULATOR
    const mosaico_peer_message_t message = {
        .type = type, .source_id = sender->device_id, .target_id = target,
        .session_id = session, .sequence = ++mock_sequence,
        .local_edge = local_edge, .peer_edge = peer_edge, .relative_rotation = rotation,
        .payload_len = greeting, .payload = {HELLO},
    };
    return xQueueSend(inbox, &message, 0) == pdPASS;
#else
    (void)sender;
    const uint8_t hello = HELLO;
    return mosaico_peer_link_send_broadcast_to(type, target, session, local_edge, peer_edge,
                                               rotation, greeting ? &hello : NULL, greeting) == ESP_OK;
#endif
}

static void session_event(const mosaico_peer_session_event_t *event, void *context)
{
    mosaico_peer_session_manager_t *sender = context;
    if (event->type == MOSAICO_PEER_SESSION_EVENT_SEND) {
        send_frame(sender, event->message_type, event->target_id, event->session_id,
                   event->local_edge, event->peer_edge, event->relative_rotation);
        return;
    }
    if (sender != &sessions) {
        return;
    }
    for (unsigned i = 0; i < sizeof(edges) / sizeof(*edges); i++) {
        if (edges[i] == event->local_edge) {
            last_sequence[i] = 0;
            break;
        }
    }
    atomic_fetch_or(&events, event->type == MOSAICO_PEER_SESSION_EVENT_ATTACHED ?
                    PET_LINK_JOINED : PET_LINK_LEFT);
}

static bool send_greetings(mosaico_peer_session_manager_t *sender)
{
    bool sent = false;
    for (unsigned i = 0; i < sizeof(edges) / sizeof(*edges); i++) {
        const mosaico_peer_session_slot_t *slot = mosaico_peer_session_get(sender, edges[i]);
        if (slot && slot->state == MOSAICO_PEER_SESSION_COMMITTED && slot->local_present) {
            sent |= send_frame(sender, MOSAICO_PEER_MSG_APP_DATA, slot->peer_id, slot->session_id,
                               slot->local_edge, slot->peer_edge, slot->relative_rotation);
        }
    }
    return sent;
}

static void deliver_frame(const mosaico_peer_message_t *message, uint32_t now)
{
    mosaico_peer_session_manager_t *receiver = &sessions;
#if CONFIG_AEROCUB_SIMULATOR
    if (message->source_id == sessions.device_id) {
        receiver = &mock_neighbor;
    }
#endif
    if (message->type != MOSAICO_PEER_MSG_APP_DATA) {
        mosaico_peer_session_receive(receiver, message, now);
        return;
    }
    if (message->target_id != receiver->device_id || message->payload_len != 1 ||
        message->payload[0] != HELLO) {
        return;
    }
    const mosaico_peer_session_slot_t *slot = mosaico_peer_session_get(receiver, message->peer_edge);
    if (!slot || slot->state != MOSAICO_PEER_SESSION_COMMITTED || !slot->local_present ||
        slot->peer_id != message->source_id || slot->session_id != message->session_id ||
        slot->peer_edge != message->local_edge || slot->relative_rotation != message->relative_rotation) {
        return;
    }
#if CONFIG_AEROCUB_SIMULATOR
    if (receiver == &mock_neighbor) {
        ESP_LOGI(TAG, "mock neighbor received greeting");
        return;
    }
#endif
    for (unsigned i = 0; i < sizeof(edges) / sizeof(*edges); i++) {
        if (edges[i] == message->peer_edge && (!last_sequence[i] ||
            (int32_t)(message->sequence - last_sequence[i]) > 0)) {
            last_sequence[i] = message->sequence;
            atomic_fetch_or(&events, PET_LINK_RECEIVED);
            break;
        }
    }
}

#if CONFIG_AEROCUB_SIMULATOR
void pet_link_mock_input(char command)
{
    if (command == '[' || command == ']' || command == '^') {
        atomic_store(&mock_command, command);
    }
}

static void update_contact(uint32_t now)
{
    const unsigned command = atomic_exchange(&mock_command, 0);
    if (command == '[' && !mock_docked) {
        mock_docked = true;
        mosaico_peer_session_local_contact(&sessions, MOSAICO_EDGE_RIGHT, 0, now);
        mosaico_peer_session_local_contact(&mock_neighbor, MOSAICO_EDGE_LEFT, 0, now);
    } else if (command == ']' && mock_docked) {
        mock_docked = false;
        mosaico_peer_session_local_release(&sessions, MOSAICO_EDGE_RIGHT, now);
        mosaico_peer_session_local_release(&mock_neighbor, MOSAICO_EDGE_LEFT, now);
    } else if (command == '^') {
        send_greetings(&mock_neighbor);
    }
    mosaico_peer_session_tick(&mock_neighbor, now);
}
#else
static void contact_event(const mosaico_mag_presence_event_t *event, void *context)
{
    (void)context;
    if (radio_on) {
        if (event->type == MOSAICO_MAG_PRESENCE_CONTACT) {
            mosaico_peer_session_local_contact(&sessions, event->edge, 0, event->timestamp_ms);
        } else {
            mosaico_peer_session_local_release(&sessions, event->edge, event->timestamp_ms);
        }
    }
}

static void update_contact(uint32_t now)
{
    struct bmm150_mag_data right = {0}, left = {0};
    const bool right_ok = bsp_magnetometer_read(BSP_MAGNETOMETER_0, &right) == ESP_OK;
    const bool left_ok = bsp_magnetometer_read(BSP_MAGNETOMETER_1, &left) == ESP_OK;
    const mosaico_mag_sample_t sample = {
        .right = {.valid = right_ok, .x = right.x, .y = right.y, .z = right.z},
        .left = {.valid = left_ok, .x = left.x, .y = left.y, .z = left.z},
        .timestamp_ms = now,
    };
    mosaico_mag_classification_t result;
    const mosaico_mag_calibration_state_t previous = classifier.calibration_state;
    if (mosaico_mag_classifier_process(&classifier, &sample, &result) == ESP_OK) {
        if (classifier.calibration_state != previous) {
            if (classifier.calibration_state == MOSAICO_MAG_CALIBRATION_READY) {
                ESP_LOGI(TAG, "Ready to dock");
            } else if (classifier.calibration_state == MOSAICO_MAG_CALIBRATION_FAILED) {
                ESP_LOGW(TAG, "Separate the kits for docking calibration");
            }
        }
        mosaico_mag_presence_tracker_process(&presence, &result);
    }
}

static bool update_radio(uint32_t now)
{
    static uint32_t last_contact, last_attempt;
    if (presence.attached_mask) {
        last_contact = now;
        if (!radio_on && (!last_attempt || now - last_attempt >= RADIO_RETRY_MS)) {
            last_attempt = now;
            mosaico_peer_link_config_t config = MOSAICO_PEER_LINK_CONFIG_DEFAULT();
            config.network_id = 0x4145524F; // AERO
            config.receive_queue_depth = QUEUE_DEPTH;
            const esp_err_t status = mosaico_peer_link_init(&config, receive_frame, NULL);
            if (status != ESP_OK) {
                ESP_LOGW(TAG, "Radio unavailable: %s", esp_err_to_name(status));
                return true;
            }
            radio_on = true;
            mosaico_peer_session_init(&sessions, mosaico_peer_link_get_device_id(), NULL,
                                      session_event, &sessions);
            for (unsigned i = 0; i < sizeof(edges) / sizeof(*edges); i++) {
                if (presence.attached_mask & mosaico_edge_to_mask(edges[i])) {
                    mosaico_peer_session_local_contact(&sessions, edges[i], 0, now);
                }
            }
        }
    } else if (radio_on && now - last_contact >= RADIO_IDLE_MS) {
        const esp_err_t status = mosaico_peer_link_deinit();
        radio_on = false;
        xQueueReset(inbox);
        if (status != ESP_OK) {
            ESP_LOGW(TAG, "Could not stop the radio: %s", esp_err_to_name(status));
            return false;
        }
    }
    return true;
}
#endif

static void link_worker(void *context)
{
    (void)context;
#if CONFIG_AEROCUB_SIMULATOR
    mosaico_peer_session_init(&sessions, 1, NULL, session_event, &sessions);
    mosaico_peer_session_init(&mock_neighbor, 2, NULL, session_event, &mock_neighbor);
#else
    if (bsp_magnetometer_init_all() != ESP_OK ||
        mosaico_mag_classifier_init(&classifier, &MOSAICO_MAG_CALIBRATION_S31_V1) != ESP_OK ||
        mosaico_mag_presence_tracker_init(&presence, NULL, contact_event, NULL) != ESP_OK) {
        ESP_LOGW(TAG, "Magnetic docking unavailable");
        vTaskDelete(NULL);
        return;
    }
#endif
    uint32_t last_greet = 0;
    for (;;) {
        const uint32_t now = esp_timer_get_time() / 1000;
        update_contact(now);
#if !CONFIG_AEROCUB_SIMULATOR
        if (!update_radio(now)) {
            break;
        }
        if (!radio_on) {
            atomic_store(&greet_requested, false);
            vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
            continue;
        }
#endif
        mosaico_peer_message_t message;
        for (unsigned i = 0; i < QUEUE_DEPTH && xQueueReceive(inbox, &message, 0) == pdPASS; i++) {
            deliver_frame(&message, now);
        }
        mosaico_peer_session_tick(&sessions, now);
        if (atomic_exchange(&greet_requested, false) &&
            (!last_greet || now - last_greet >= GREET_INTERVAL_MS) && send_greetings(&sessions)) {
            last_greet = now;
            atomic_fetch_or(&events, PET_LINK_SENT);
        }
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
    }
    vTaskDelete(NULL);
}

void pet_link_start(void)
{
    inbox = xQueueCreateStatic(QUEUE_DEPTH, sizeof(mosaico_peer_message_t), inbox_storage, &inbox_queue);
    if (xTaskCreate(link_worker, "pet_link", 4096, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Docking task unavailable");
    }
}

void pet_link_greet(void)
{
    atomic_store(&greet_requested, true);
}

unsigned pet_link_take_events(void)
{
    return atomic_exchange(&events, 0);
}
