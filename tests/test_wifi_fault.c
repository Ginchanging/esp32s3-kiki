/* Offline explanations: reason codes and check stages map to Wi-Fi page faults. */
#include <assert.h>
#include <stdio.h>

#include "dash_wifi.h"

int main(void)
{
    /* The 2026-11-25 case: the extension's hotspot was full. */
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_AUTH, 5, false) == DASH_WIFI_FAULT_HOTSPOT_FULL);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_AUTH, 5, false) == DASH_WIFI_FAULT_CAMPUS_FULL);

    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_AUTH, 201, false) == DASH_WIFI_FAULT_HOTSPOT_MISSING);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_AUTH, 201, false) == DASH_WIFI_FAULT_CAMPUS_MISSING);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_NO_AP, 0, false) == DASH_WIFI_FAULT_CAMPUS_MISSING);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_AUTH, 210, false) == DASH_WIFI_FAULT_CAMPUS_SECURITY);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_AP_SECURITY, 0, false) == DASH_WIFI_FAULT_CAMPUS_SECURITY);

    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_AUTH, 15, false) == DASH_WIFI_FAULT_HOTSPOT_PASSWORD);
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_AUTH, 204, false) == DASH_WIFI_FAULT_HOTSPOT_PASSWORD);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_AUTH, 15, false) == DASH_WIFI_FAULT_TIMEOUT);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_AUTH, 23, false) == DASH_WIFI_FAULT_CAMPUS_REJECTED);
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_AUTH, 23, false) == DASH_WIFI_FAULT_OTHER);

    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_DHCP, 0, true) == DASH_WIFI_FAULT_HOTSPOT_NO_IP);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_DHCP, 0, true) == DASH_WIFI_FAULT_CAMPUS_NO_IP);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_NEEDS_SETUP, 0, false) == DASH_WIFI_FAULT_NO_PROFILE);
    assert(dash_wifi_fault(false, DASH_WIFI_STAGE_CLOCK, 0, false) == DASH_WIFI_FAULT_CLOCK);
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_AUTH, 200, false) == DASH_WIFI_FAULT_SIGNAL_LOST);
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_AUTH, 0, true) == DASH_WIFI_FAULT_TIMEOUT);
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_SCAN_ERROR, 0, false) == DASH_WIFI_FAULT_SCAN);
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_AUTH, 77, false) == DASH_WIFI_FAULT_OTHER);
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_ONLINE, 0, false) == DASH_WIFI_FAULT_NONE);
    assert(dash_wifi_fault(true, DASH_WIFI_STAGE_IDLE, 0, false) == DASH_WIFI_FAULT_NONE);

    /* The page only explains while offline, after a finished check. */
    dash_wifi_status_t status = {.check_valid = true, .stage = DASH_WIFI_STAGE_AUTH, .reason = 5};
    assert(dash_wifi_status_fault(&status) == DASH_WIFI_FAULT_HOTSPOT_FULL);
    status.direct = true;
    assert(dash_wifi_status_fault(&status) == DASH_WIFI_FAULT_CAMPUS_FULL);
    status.online = true;
    assert(dash_wifi_status_fault(&status) == DASH_WIFI_FAULT_NONE);
    status.online = false;
    status.check_valid = false;
    assert(dash_wifi_status_fault(&status) == DASH_WIFI_FAULT_NONE);

    puts("wifi fault ok");
    return 0;
}
