#include "esp_check.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "ezbee/diag.h"
#include "ezbee/zcl/cluster/custom.h"

#include "router_diagnostics.h"
#include "router_health.h"

#define SENSOR_ENDPOINT 1
#define SENSOR_STATUS_CLUSTER 0xfc00

static const char *TAG = "router_diagnostics";
static router_counter_t s_relayed;
static router_counter_t s_retries;
static router_counter_t s_failures;
static router_counter_t s_discoveries;
static router_counter_t s_buffer_failures;

void router_diagnostics_add_attributes(ezb_zcl_cluster_desc_t cluster)
{
    router_statistics_t statistics = {
        .reset_reason = esp_reset_reason(),
        .last_network_status = UINT8_MAX,
    };
    uint8_t data[ROUTER_STATISTICS_SIZE + 1];
    router_statistics_encode(&statistics, data);
    ESP_ERROR_CHECK(esp_zigbee_err_to_esp(ezb_zcl_custom_cluster_desc_add_attr(
                                              cluster, ROUTER_STATISTICS_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_OCTSTR,
                                              EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_REPORTING, data)));
}

void router_diagnostics_update(router_network_state_t state, uint32_t attempts, uint8_t last_status)
{
    router_statistics_t statistics = {
        .network_state = state,
        .reset_reason = esp_reset_reason(),
        .channel = ezb_nwk_get_current_channel(),
        .uptime = esp_timer_get_time() / 1000000,
        .free_heap = esp_get_free_heap_size(),
        .minimum_free_heap = esp_get_minimum_free_heap_size(),
        .relayed_packets = router_counter_update(&s_relayed, ezb_diag_get_counter(EZB_DIAG_COUNTER_RELAYED_UNICAST)),
        .tx_retries = router_counter_update(&s_retries, ezb_diag_get_counter(EZB_DIAG_COUNTER_APS_TX_UNICAST_RETRY)),
        .tx_failures = router_counter_update(&s_failures, ezb_diag_get_counter(EZB_DIAG_COUNTER_APS_TX_UNICAST_FAIL)),
        .route_discoveries = router_counter_update(&s_discoveries, ezb_diag_get_counter(EZB_DIAG_COUNTER_ROUTE_DISCOVERY_INITIATED)),
        .buffer_failures = router_counter_update(&s_buffer_failures, ezb_diag_get_counter(EZB_DIAG_COUNTER_BUFFER_ALLOC_FAILURE)),
        .commissioning_attempts = attempts,
        .child_capacity = ezb_nwk_get_max_children(),
        .last_network_status = last_status,
    };
    ezb_nwk_get_tx_power(&statistics.tx_power);

    ezb_nwk_info_iterator_t iterator = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_neighbor_info_t neighbor;
    while (ezb_nwk_get_next_neighbor(&iterator, &neighbor) == EZB_ERR_NONE) {
        statistics.neighbors++;
        if (neighbor.relationship == EZB_NWK_RELATIONSHIP_CHILD) {
            statistics.children++;
        }
    }
    iterator = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_route_info_t route;
    while (ezb_nwk_get_next_route(&iterator, &route) == EZB_ERR_NONE) {
        if (route.flags.status == EZB_NWK_ROUTE_STATE_ACTIVE) {
            statistics.routes++;
        }
    }

    uint8_t data[ROUTER_STATISTICS_SIZE + 1];
    router_statistics_encode(&statistics, data);
    ezb_zcl_status_t status = ezb_zcl_set_attr_value(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, EZB_ZCL_CLUSTER_SERVER,
                                                     ROUTER_STATISTICS_ATTRIBUTE, EZB_ZCL_STD_MANUF_CODE, data, false);
    if (status != EZB_ZCL_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "Router statistics update failed: 0x%x", status);
        return;
    }
    if (ezb_bdb_dev_joined()) {
        const ezb_zcl_report_attr_cmd_t report = {
            .cmd_ctrl = {
                .dst_addr.addr_mode = EZB_ADDR_MODE_NONE,
                .src_ep = SENSOR_ENDPOINT,
                .cluster_id = SENSOR_STATUS_CLUSTER,
                .fc.direction = EZB_ZCL_CMD_DIRECTION_TO_CLI,
                .fc.dis_default_rsp = true,
            },
            .payload.attr_id = ROUTER_STATISTICS_ATTRIBUTE,
        };
        ezb_err_t err = ezb_zcl_report_attr_cmd_req(&report);
        if (err != EZB_ERR_NONE) {
            ESP_LOGD(TAG, "Router statistics report deferred: 0x%x", err);
        }
    }
}
