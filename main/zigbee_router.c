#include <math.h>
#include <string.h>

#include "esp_check.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_zigbee.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "ezbee/zcl/cluster/analog_input_desc.h"
#include "ezbee/zcl/cluster/basic_desc.h"
#include "ezbee/zcl/cluster/custom.h"
#include "ezbee/zcl/cluster/identify_desc.h"
#include "ezbee/zcl/cluster/simple_measurement.h"

#include "zigbee_router.h"
#include "router_diagnostics.h"
#include "router_health.h"
#include "firmware_version.h"
#include "ota_image.h"
#include "zigbee_ota.h"

#define ROUTER_READY BIT0
#define ROUTER_FRAMEWORK_READY BIT1
#define ROUTER_REFRESH BIT2
#define ROUTER_HEALTH_STOPPED BIT3
#define SENSOR_ENDPOINT 1
#define SENSOR_DEVICE_ID 0x000c
#define SENSOR_STATUS_CLUSTER 0xfc00
#define SENSOR_MODEL_ATTRIBUTE 0
#define SENSOR_STATE_ATTRIBUTE 1
#define ZIGBEE_ALL_CHANNELS 0x07fff800UL
#define ZIGBEE_TX_POWER_DBM 20

typedef struct {
    sen6x_value_t value;
    uint8_t endpoint;
    const char *description;
} analog_sensor_t;

static const analog_sensor_t s_analog_sensors[] = {
    {SEN6X_PM1, 2, "PM1.0"},
    {SEN6X_PM4, 3, "PM4.0"},
    {SEN6X_PM10, 4, "PM10.0"},
    {SEN6X_VOC_INDEX, 5, "VOC index"},
    {SEN6X_NOX_INDEX, 6, "NOx index"},
    {SEN6X_FORMALDEHYDE, 7, "Formaldehyde ppb"},
};

static const char *TAG = "zigbee_router";
static EventGroupHandle_t s_events;
static router_retry_t s_retry;
static bool s_initialized;
static bool s_commissioning_active;
static bool s_network_lost;
static int64_t s_attempt_started;
static uint32_t s_commissioning_attempts;
static uint8_t s_last_network_status = UINT8_MAX;

static void check_zigbee(ezb_err_t error)
{
    ESP_ERROR_CHECK(esp_zigbee_err_to_esp(error));
}

static void add_cluster(ezb_af_ep_desc_t endpoint, ezb_zcl_cluster_desc_t cluster)
{
    ESP_ERROR_CHECK(cluster != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    check_zigbee(ezb_af_endpoint_add_cluster_desc(endpoint, cluster));
}

static ezb_af_ep_desc_t create_endpoint(uint8_t id)
{
    const ezb_af_ep_config_t config = {
        .ep_id = id,
        .app_profile_id = EZB_AF_HA_PROFILE_ID,
        .app_device_id = SENSOR_DEVICE_ID,
    };
    ezb_af_ep_desc_t endpoint = ezb_af_create_endpoint_desc(&config);
    ESP_ERROR_CHECK(endpoint != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    return endpoint;
}

static void create_basic_cluster(ezb_af_ep_desc_t endpoint)
{
    const ezb_zcl_basic_cluster_server_config_t config = {
        .zcl_version = EZB_ZCL_BASIC_ZCL_VERSION_DEFAULT_VALUE,
        .power_source = EZB_ZCL_BASIC_POWER_SOURCE_DC_SOURCE,
    };
    ezb_zcl_cluster_desc_t cluster = ezb_zcl_basic_create_cluster_desc(&config, EZB_ZCL_CLUSTER_SERVER);
    ESP_ERROR_CHECK(cluster != NULL ? ESP_OK : ESP_ERR_NO_MEM);

    check_zigbee(ezb_zcl_basic_cluster_desc_add_attr(cluster, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, "\x08" "DIY-SEN6"));
    check_zigbee(ezb_zcl_basic_cluster_desc_add_attr(cluster, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, "\x0c" "SEN6x-Router"));
    uint8_t build_id[sizeof(FIRMWARE_VERSION)] = {sizeof(FIRMWARE_VERSION) - 1};
    memcpy(build_id + 1, FIRMWARE_VERSION, sizeof(FIRMWARE_VERSION) - 1);
    check_zigbee(ezb_zcl_basic_cluster_desc_add_attr(cluster, EZB_ZCL_ATTR_BASIC_SW_BUILD_ID_ID, build_id));
    const uint8_t hardware_version = OTA_HARDWARE_VERSION;
    check_zigbee(ezb_zcl_basic_cluster_desc_add_attr(cluster, EZB_ZCL_ATTR_BASIC_HW_VERSION_ID, &hardware_version));
    add_cluster(endpoint, cluster);
}

static void create_measurement_endpoint(ezb_af_device_desc_t device)
{
    ezb_af_ep_desc_t endpoint = create_endpoint(SENSOR_ENDPOINT);
    create_basic_cluster(endpoint);
    zigbee_ota_add_cluster(endpoint);
    add_cluster(endpoint, ezb_zcl_identify_create_cluster_desc(NULL, EZB_ZCL_CLUSTER_SERVER));

    const ezb_zcl_temperature_measurement_cluster_server_config_t temperature = {
        .measured_value = INT16_MIN,
        .min_measured_value = -4000,
        .max_measured_value = 8500,
    };
    const ezb_zcl_rel_humidity_measurement_cluster_server_config_t humidity = {
        .measured_value = UINT16_MAX,
        .min_measured_value = 0,
        .max_measured_value = 10000,
    };
    const ezb_zcl_pm2_5_measurement_cluster_server_config_t pm2_5 = {
        .measured_value = NAN,
        .min_measured_value = 0.0f,
        .max_measured_value = EZB_ZCL_PM2_5_MEASUREMENT_MAX_MEASURED_VALUE_MAX_VALUE,
    };
    add_cluster(endpoint, ezb_zcl_temperature_measurement_create_cluster_desc(&temperature, EZB_ZCL_CLUSTER_SERVER));
    add_cluster(endpoint, ezb_zcl_rel_humidity_measurement_create_cluster_desc(&humidity, EZB_ZCL_CLUSTER_SERVER));
    add_cluster(endpoint, ezb_zcl_pm2_5_measurement_create_cluster_desc(&pm2_5, EZB_ZCL_CLUSTER_SERVER));

    const ezb_zcl_carbon_dioxide_measurement_cluster_server_config_t co2 = {
        .measured_value = NAN,
        .min_measured_value = 0.0f,
        .max_measured_value = 0.065534f,
    };
    add_cluster(endpoint, ezb_zcl_carbon_dioxide_measurement_create_cluster_desc(&co2, EZB_ZCL_CLUSTER_SERVER));
    const ezb_zcl_custom_cluster_config_t status_config = {.cluster_id = SENSOR_STATUS_CLUSTER};
    ezb_zcl_cluster_desc_t status = ezb_zcl_custom_create_cluster_desc(&status_config, EZB_ZCL_CLUSTER_SERVER);
    ESP_ERROR_CHECK(status != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    uint8_t sensor_model = UINT8_MAX;
    uint8_t sensor_state = SEN6X_STATE_ABSENT;
    uint16_t revision = 1;
    uint8_t access = EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_REPORTING;
    check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(status, SENSOR_MODEL_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_ENUM8,
                                                      access, &sensor_model));
    check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(status, SENSOR_STATE_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_ENUM8,
                                                      access, &sensor_state));
    if (ezb_zcl_cluster_get_attr_desc(status, EZB_ZCL_ATTR_GLOBAL_CLUSTER_REVISION_ID, EZB_ZCL_STD_MANUF_CODE) == NULL) {
        check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(status, EZB_ZCL_ATTR_GLOBAL_CLUSTER_REVISION_ID,
                                                          EZB_ZCL_ATTR_TYPE_UINT16, EZB_ZCL_ATTR_ACCESS_READ, &revision));
    }
    router_diagnostics_add_attributes(status);
    add_cluster(endpoint, status);
    check_zigbee(ezb_af_device_add_endpoint_desc(device, endpoint));
}

static void create_analog_endpoint(ezb_af_device_desc_t device, const analog_sensor_t *sensor)
{
    ezb_af_ep_desc_t endpoint = create_endpoint(sensor->endpoint);
    const ezb_zcl_analog_input_cluster_server_config_t config = {
        .present_value = NAN,
        .status_flags = EZB_ZCL_ANALOG_INPUT_STATUS_FLAGS_FAULT,
    };
    ezb_zcl_cluster_desc_t cluster = ezb_zcl_analog_input_create_cluster_desc(&config, EZB_ZCL_CLUSTER_SERVER);
    ESP_ERROR_CHECK(cluster != NULL ? ESP_OK : ESP_ERR_NO_MEM);

    uint8_t description[33] = {0};
    description[0] = strlen(sensor->description);
    memcpy(description + 1, sensor->description, description[0]);
    check_zigbee(ezb_zcl_analog_input_cluster_desc_add_attr(cluster, EZB_ZCL_ATTR_ANALOG_INPUT_DESCRIPTION_ID, description));
    add_cluster(endpoint, cluster);
    check_zigbee(ezb_af_device_add_endpoint_desc(device, endpoint));
}

static void register_device(void)
{
    ezb_af_device_desc_t device = ezb_af_create_device_desc();
    ESP_ERROR_CHECK(device != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    create_measurement_endpoint(device);
    for (unsigned i = 0; i < sizeof(s_analog_sensors) / sizeof(s_analog_sensors[0]); i++) {
        create_analog_endpoint(device, &s_analog_sensors[i]);
    }
    check_zigbee(ezb_af_device_desc_register(device));
    zigbee_ota_start(SENSOR_ENDPOINT);
}

static void schedule_commissioning(void)
{
    if (!s_commissioning_active) {
        router_retry_schedule(&s_retry, esp_timer_get_time(), esp_random() % 1001);
    }
}

static void start_commissioning(ezb_bdb_comm_mode_mask_t mode)
{
    ezb_nwk_set_tx_power(ZIGBEE_TX_POWER_DBM);
    if (mode == EZB_BDB_MODE_INITIALIZATION) {
        ezb_bdb_set_router_rejoin_required(true);
    }
    s_commissioning_active = true;
    s_attempt_started = esp_timer_get_time();
    s_commissioning_attempts++;
    ezb_err_t err = ezb_bdb_start_top_level_commissioning(mode);
    if (err != EZB_ERR_NONE) {
        s_commissioning_active = false;
        ESP_LOGW(TAG, "Commissioning request failed: 0x%x", err);
        schedule_commissioning();
    }
}

static void network_restored(void)
{
    ezb_nwk_set_tx_power(ZIGBEE_TX_POWER_DBM);
    int8_t power;
    ezb_nwk_get_tx_power(&power);
    ESP_LOGI(TAG, "Zigbee transmit power: %d dBm", power);
    s_network_lost = false;
    s_commissioning_active = false;
    router_retry_init(&s_retry);
    xEventGroupSetBits(s_events, ROUTER_REFRESH);
}

static router_network_state_t network_state(void)
{
    if (ezb_bdb_is_factory_new()) {
        return ROUTER_NETWORK_JOINING;
    }
    if (!s_initialized || s_network_lost || s_commissioning_active || !ezb_bdb_dev_joined()) {
        return ROUTER_NETWORK_RECOVERING;
    }
    return ROUTER_NETWORK_ONLINE;
}

static void network_maintenance_task(void *arg)
{
    xEventGroupWaitBits(s_events, ROUTER_FRAMEWORK_READY, pdFALSE, pdTRUE, portMAX_DELAY);
    int64_t diagnostics_updated_at = -30000000;
    router_network_state_t previous_state = ROUTER_NETWORK_JOINING;

    while (true) {
        if ((xEventGroupGetBits(s_events) & ROUTER_FRAMEWORK_READY) == 0) {
            xEventGroupSetBits(s_events, ROUTER_HEALTH_STOPPED);
            vTaskDelete(NULL);
        }
        if (esp_zigbee_lock_acquire(pdMS_TO_TICKS(100))) {
            int64_t now = esp_timer_get_time();
            zigbee_ota_poll(network_state() == ROUTER_NETWORK_ONLINE, now);
            if (s_commissioning_active && now - s_attempt_started >= 180000000 &&
                    ezb_bdb_get_commissioning_status() != EZB_BDB_STATUS_IN_PROGRESS) {
                s_commissioning_active = false;
                schedule_commissioning();
            }
            if (s_initialized && !ezb_bdb_dev_joined()) {
                schedule_commissioning();
            }
            if (!s_commissioning_active && ezb_bdb_get_commissioning_status() != EZB_BDB_STATUS_IN_PROGRESS &&
                    router_retry_take(&s_retry, now)) {
                ezb_bdb_comm_mode_mask_t mode = s_initialized && ezb_bdb_is_factory_new()
                                                ? EZB_BDB_MODE_NETWORK_STEERING : EZB_BDB_MODE_INITIALIZATION;
                start_commissioning(mode);
            }
            router_network_state_t state = network_state();
            if (now - diagnostics_updated_at >= 30000000 || state != previous_state) {
                router_diagnostics_update(state, s_commissioning_attempts, s_last_network_status);
                diagnostics_updated_at = now;
                previous_state = state;
            }
            esp_zigbee_lock_release();
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static bool signal_handler(const ezb_app_signal_t *signal)
{
    ezb_app_signal_type_t type = ezb_app_signal_get_type(signal);

    switch (type) {
    case EZB_ZDO_SIGNAL_SKIP_STARTUP:
        xEventGroupSetBits(s_events, ROUTER_FRAMEWORK_READY);
        start_commissioning(EZB_BDB_MODE_INITIALIZATION);
        break;
    case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case EZB_BDB_SIGNAL_DEVICE_REBOOT: {
        s_commissioning_active = false;
        ezb_bdb_comm_status_t status = *(ezb_bdb_comm_status_t *)ezb_app_signal_get_params(signal);
        if (status != EZB_BDB_STATUS_SUCCESS) {
            ESP_LOGW(TAG, "Startup failed: 0x%x", status);
            schedule_commissioning();
            break;
        }
        xEventGroupSetBits(s_events, ROUTER_READY);
        s_initialized = true;
        if (ezb_bdb_is_factory_new()) {
            ESP_LOGI(TAG, "Open permit join in Zigbee2MQTT to pair");
            schedule_commissioning();
        } else if (ezb_bdb_dev_joined()) {
            network_restored();
            ESP_LOGI(TAG, "Router restored on PAN 0x%04x, channel %u", ezb_nwk_get_panid(), ezb_nwk_get_current_channel());
        } else {
            s_network_lost = true;
            schedule_commissioning();
        }
        break;
    }
    case EZB_BDB_SIGNAL_STEERING: {
        s_commissioning_active = false;
        ezb_bdb_comm_status_t status = *(ezb_bdb_comm_status_t *)ezb_app_signal_get_params(signal);
        if (status == EZB_BDB_STATUS_SUCCESS) {
            network_restored();
            ESP_LOGI(TAG, "Router joined PAN 0x%04x, channel %u, address 0x%04x", ezb_nwk_get_panid(),
                     ezb_nwk_get_current_channel(), ezb_nwk_get_short_address());
        } else {
            ESP_LOGW(TAG, "Pairing failed: 0x%x; retrying", status);
            schedule_commissioning();
        }
        break;
    }
    case EZB_NWK_SIGNAL_NO_ACTIVE_LINKS_LEFT:
        if (s_initialized && !ezb_bdb_is_factory_new()) {
            s_network_lost = true;
            ESP_LOGW(TAG, "No active router links; scheduling network recovery");
            schedule_commissioning();
        }
        break;
    case EZB_NWK_SIGNAL_NETWORK_STATUS: {
        const ezb_nwk_signal_network_status_params_t *params = ezb_app_signal_get_params(signal);
        s_last_network_status = params->status;
        ESP_LOGW(TAG, "Network status 0x%02x for address 0x%04x", params->status, params->network_addr);
        break;
    }
    case EZB_ZDO_SIGNAL_LEAVE: {
        const ezb_zdo_signal_leave_params_t *params = ezb_app_signal_get_params(signal);
        ESP_LOGI(TAG, "Network leave type 0x%x", params->leave_type);
        if (params->leave_type == EZB_ZDO_LEAVE_TYPE_RESET) {
            esp_zigbee_factory_reset();
        } else {
            s_network_lost = true;
            schedule_commissioning();
        }
        break;
    }
    default:
        ESP_LOGD(TAG, "%s", ezb_app_signal_to_string(type));
        break;
    }
    return true;
}

static void zigbee_task(void *arg)
{
    const esp_zigbee_config_t config = {
        .device_config = {
            .device_type = EZB_NWK_DEVICE_TYPE_ROUTER,
            .install_code_policy = false,
            .zczr_config.max_children = CONFIG_ZIGBEE_MAX_CHILDREN,
        },
        .platform_config = {
            .storage_partition_name = "nvs",
            .radio_config.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE,
        },
    };
    ESP_ERROR_CHECK(esp_zigbee_init(&config));
    check_zigbee(ezb_bdb_set_primary_channel_set(ZIGBEE_ALL_CHANNELS));
    check_zigbee(ezb_bdb_set_secondary_channel_set(0));
    ezb_aps_secur_enable_distributed_security(false);
    check_zigbee(ezb_app_signal_add_handler(signal_handler));
    register_device();

    const ezb_af_node_power_desc_t power = {
        .current_power_mode = EZB_AF_NODE_POWER_MODE_SYNC_ON_WHEN_IDLE,
        .available_power_sources = EZB_AF_NODE_POWER_SOURCE_CONSTANT_POWER,
        .current_power_source = EZB_AF_NODE_POWER_SOURCE_CONSTANT_POWER,
        .current_power_source_level = EZB_AF_NODE_POWER_SOURCE_LEVEL_100_PERCENT,
    };
    check_zigbee(ezb_af_set_node_power_desc(&power));
    ESP_ERROR_CHECK(esp_zigbee_start(false));
    ESP_ERROR_CHECK(esp_zigbee_launch_mainloop());
    xEventGroupClearBits(s_events, ROUTER_READY | ROUTER_FRAMEWORK_READY | ROUTER_REFRESH);
    xEventGroupWaitBits(s_events, ROUTER_HEALTH_STOPPED, pdFALSE, pdTRUE, portMAX_DELAY);
    router_retry_init(&s_retry);
    ESP_ERROR_CHECK(esp_zigbee_deinit());
    vTaskDelete(NULL);
}

esp_err_t zigbee_router_start(void)
{
    ESP_RETURN_ON_FALSE(s_events == NULL, ESP_ERR_INVALID_STATE, TAG, "Router already started");
    s_events = xEventGroupCreate();
    ESP_RETURN_ON_FALSE(s_events != NULL, ESP_ERR_NO_MEM, TAG, "Event group creation failed");
    router_retry_init(&s_retry);
    ESP_RETURN_ON_FALSE(xTaskCreate(network_maintenance_task, "router_health", 4096, NULL, 3, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "Network maintenance task creation failed");
    ESP_RETURN_ON_FALSE(xTaskCreate(zigbee_task, "zigbee_router", 6144, NULL, 5, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "Zigbee task creation failed");
    return ESP_OK;
}

bool zigbee_router_is_ready(void)
{
    return s_events != NULL && (xEventGroupGetBits(s_events) & ROUTER_READY) != 0;
}

bool zigbee_router_needs_refresh(void)
{
    return s_events != NULL && (xEventGroupGetBits(s_events) & ROUTER_REFRESH) != 0;
}

void zigbee_router_pair(void)
{
    if (!zigbee_router_is_ready() || !esp_zigbee_lock_acquire(portMAX_DELAY)) {
        return;
    }
    if (ezb_bdb_is_factory_new() || s_network_lost || !ezb_bdb_dev_joined()) {
        if (!s_commissioning_active) {
            router_retry_init(&s_retry);
        }
        schedule_commissioning();
    } else {
        ESP_LOGI(TAG, "Already paired; hold button for 5 seconds to reset and pair again");
    }
    esp_zigbee_lock_release();
}

void zigbee_router_reset(void)
{
    if (!zigbee_router_is_ready() || !esp_zigbee_lock_acquire(portMAX_DELAY)) {
        return;
    }
    ESP_LOGW(TAG, "Factory reset requested");
    router_retry_init(&s_retry);
    esp_zigbee_factory_reset();
}

static void set_attribute(uint8_t endpoint, uint16_t cluster, uint16_t attribute, const void *value)
{
    ezb_zcl_status_t status = ezb_zcl_set_attr_value(endpoint, cluster, EZB_ZCL_CLUSTER_SERVER, attribute,
                                                     EZB_ZCL_STD_MANUF_CODE, (void *)value, false);
    if (status != EZB_ZCL_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "Attribute update failed on endpoint %u, cluster 0x%04x: 0x%x", endpoint, cluster, status);
    }
}

static void report_attribute(uint8_t endpoint, uint16_t cluster, uint16_t attribute)
{
    const ezb_zcl_report_attr_cmd_t command = {
        .cmd_ctrl = {
            .dst_addr.addr_mode = EZB_ADDR_MODE_NONE,
            .src_ep = endpoint,
            .cluster_id = cluster,
            .fc.direction = EZB_ZCL_CMD_DIRECTION_TO_CLI,
            .fc.dis_default_rsp = true,
        },
        .payload.attr_id = attribute,
    };
    ezb_err_t err = ezb_zcl_report_attr_cmd_req(&command);
    if (err != EZB_ERR_NONE) {
        ESP_LOGD(TAG, "Report deferred for endpoint %u, cluster 0x%04x: 0x%x", endpoint, cluster, err);
    }
}

bool zigbee_router_publish(const sen6x_reading_t *reading, bool report_now)
{
    if (reading == NULL || !zigbee_router_is_ready() || !esp_zigbee_lock_acquire(portMAX_DELAY)) {
        return false;
    }
    report_now |= (xEventGroupGetBits(s_events) & ROUTER_REFRESH) != 0;
    const sen6x_sample_t *sample = &reading->sample;
    float value = sample->values[SEN6X_TEMPERATURE];
    int16_t temperature = isfinite(value) && value >= -40.0f && value <= 85.0f ? lroundf(value * 100.0f) : INT16_MIN;
    value = sample->values[SEN6X_HUMIDITY];
    uint16_t humidity = isfinite(value) && value >= 0.0f && value <= 100.0f ? lroundf(value * 100.0f) : UINT16_MAX;
    set_attribute(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_TEMPERATURE_MEASUREMENT, 0, &temperature);
    set_attribute(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT, 0, &humidity);
    set_attribute(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_PM2_5_MEASUREMENT, 0, &sample->values[SEN6X_PM2_5]);

    float co2 = sample->values[SEN6X_CO2] / 1000000.0f;
    set_attribute(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_CARBON_DIOXIDE_MEASUREMENT, 0, &co2);
    for (unsigned i = 0; i < sizeof(s_analog_sensors) / sizeof(s_analog_sensors[0]); i++) {
        const analog_sensor_t *sensor = &s_analog_sensors[i];
        value = sample->values[sensor->value];
        uint8_t status = isfinite(value) ? 0 : EZB_ZCL_ANALOG_INPUT_STATUS_FLAGS_FAULT;
        set_attribute(sensor->endpoint, EZB_ZCL_CLUSTER_ID_ANALOG_INPUT, EZB_ZCL_ATTR_ANALOG_INPUT_PRESENT_VALUE_ID, &value);
        set_attribute(sensor->endpoint, EZB_ZCL_CLUSTER_ID_ANALOG_INPUT, EZB_ZCL_ATTR_ANALOG_INPUT_STATUS_FLAGS_ID, &status);
    }
    uint8_t model = sen6x_model_info(reading->model) != NULL ? reading->model : UINT8_MAX;
    uint8_t state = reading->state;
    set_attribute(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, SENSOR_MODEL_ATTRIBUTE, &model);
    set_attribute(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, SENSOR_STATE_ATTRIBUTE, &state);
    if (report_now) {
        report_attribute(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_TEMPERATURE_MEASUREMENT, 0);
        report_attribute(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT, 0);
        report_attribute(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_PM2_5_MEASUREMENT, 0);
        report_attribute(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_CARBON_DIOXIDE_MEASUREMENT, 0);
        for (unsigned i = 0; i < sizeof(s_analog_sensors) / sizeof(s_analog_sensors[0]); i++) {
            report_attribute(s_analog_sensors[i].endpoint, EZB_ZCL_CLUSTER_ID_ANALOG_INPUT,
                             EZB_ZCL_ATTR_ANALOG_INPUT_PRESENT_VALUE_ID);
        }
        report_attribute(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, SENSOR_MODEL_ATTRIBUTE);
        report_attribute(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, SENSOR_STATE_ATTRIBUTE);
        report_attribute(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, ROUTER_STATISTICS_ATTRIBUTE);
    }
    xEventGroupClearBits(s_events, ROUTER_REFRESH);
    esp_zigbee_lock_release();
    return true;
}
