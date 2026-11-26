/* Offline explanations for the Wi-Fi page. Reason codes are ESP-IDF's
 * wifi_err_reason_t values; this file stays free of ESP-IDF headers. */
#include "dash_wifi.h"

dash_wifi_fault_t dash_wifi_fault(bool hotspot, dash_wifi_stage_t stage, int reason, bool timed_out)
{
    switch (reason) {
    case 5: /* ASSOC_TOOMANY: the access point has no free place */
        return hotspot ? DASH_WIFI_FAULT_HOTSPOT_FULL : DASH_WIFI_FAULT_CAMPUS_FULL;
    case 23: /* 802_1X_AUTH_FAILED */
        return hotspot ? DASH_WIFI_FAULT_OTHER : DASH_WIFI_FAULT_CAMPUS_REJECTED;
    case 2:   /* AUTH_EXPIRE */
    case 15:  /* 4WAY_HANDSHAKE_TIMEOUT: usually a wrong WPA2 password */
    case 202: /* AUTH_FAIL */
    case 204: /* HANDSHAKE_TIMEOUT */
        return hotspot ? DASH_WIFI_FAULT_HOTSPOT_PASSWORD : DASH_WIFI_FAULT_TIMEOUT;
    case 201: /* NO_AP_FOUND */
    case 211: /* NO_AP_FOUND_IN_AUTHMODE_THRESHOLD */
    case 212: /* NO_AP_FOUND_IN_RSSI_THRESHOLD */
        return hotspot ? DASH_WIFI_FAULT_HOTSPOT_MISSING : DASH_WIFI_FAULT_CAMPUS_MISSING;
    case 210: /* NO_AP_FOUND_W_COMPATIBLE_SECURITY */
        return hotspot ? DASH_WIFI_FAULT_HOTSPOT_MISSING : DASH_WIFI_FAULT_CAMPUS_SECURITY;
    case 4:   /* DISASSOC_DUE_TO_INACTIVITY */
    case 200: /* BEACON_TIMEOUT */
        return DASH_WIFI_FAULT_SIGNAL_LOST;
    default:
        break;
    }
    switch (stage) {
    case DASH_WIFI_STAGE_SCAN_ERROR:
        return DASH_WIFI_FAULT_SCAN;
    case DASH_WIFI_STAGE_NO_AP:
        return hotspot ? DASH_WIFI_FAULT_HOTSPOT_MISSING : DASH_WIFI_FAULT_CAMPUS_MISSING;
    case DASH_WIFI_STAGE_AP_SECURITY:
        return DASH_WIFI_FAULT_CAMPUS_SECURITY;
    case DASH_WIFI_STAGE_NEEDS_SETUP:
        return DASH_WIFI_FAULT_NO_PROFILE;
    case DASH_WIFI_STAGE_CLOCK:
        return DASH_WIFI_FAULT_CLOCK;
    case DASH_WIFI_STAGE_AUTH:
        return reason && !timed_out ? DASH_WIFI_FAULT_OTHER : DASH_WIFI_FAULT_TIMEOUT;
    case DASH_WIFI_STAGE_DHCP:
        return hotspot ? DASH_WIFI_FAULT_HOTSPOT_NO_IP : DASH_WIFI_FAULT_CAMPUS_NO_IP;
    case DASH_WIFI_STAGE_IDLE:
    case DASH_WIFI_STAGE_HTTPS:
    case DASH_WIFI_STAGE_ONLINE:
        break;
    }
    return reason ? DASH_WIFI_FAULT_OTHER : DASH_WIFI_FAULT_NONE;
}

dash_wifi_fault_t dash_wifi_status_fault(const dash_wifi_status_t *status)
{
    if (status->online || !status->check_valid) return DASH_WIFI_FAULT_NONE;
    return dash_wifi_fault(!status->direct, (dash_wifi_stage_t)status->stage, status->reason,
                           status->check_timed_out);
}
