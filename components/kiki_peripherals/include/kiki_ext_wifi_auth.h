#pragma once

#include <stdbool.h>
#include <string.h>

#include "kiki_ext_protocol.h"
#include "psa/crypto.h"

/* Authenticate local queries and confirms with the existing WPA2 credential. */
static inline bool kiki_ext_wifi_auth(const char *password, const void *data, size_t len,
                                     uint8_t tag[KIKI_EXT_WIFI_AUTH], bool verify)
{
    size_t key_len = strlen(password);
    if (key_len < 8 || psa_crypto_init() != PSA_SUCCESS) return false;
    const psa_algorithm_t alg = PSA_ALG_HMAC(PSA_ALG_SHA_256);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_algorithm(&attr, alg);
    psa_set_key_usage_flags(&attr, verify ? PSA_KEY_USAGE_VERIFY_MESSAGE : PSA_KEY_USAGE_SIGN_MESSAGE);
    mbedtls_svc_key_id_t key;
    if (psa_import_key(&attr, (const uint8_t *)password, key_len, &key) != PSA_SUCCESS) return false;
    size_t written = 0;
    psa_status_t status = verify ? psa_mac_verify(key, alg, data, len, tag, KIKI_EXT_WIFI_AUTH) :
                          psa_mac_compute(key, alg, data, len, tag, KIKI_EXT_WIFI_AUTH, &written);
    psa_destroy_key(key);
    return status == PSA_SUCCESS && (verify || written == KIKI_EXT_WIFI_AUTH);
}
