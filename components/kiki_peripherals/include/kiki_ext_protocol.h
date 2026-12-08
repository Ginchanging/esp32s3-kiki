#pragma once

#include <stdint.h>

/* UDP request/reply, all words big-endian. Each poll renews the subscription.
 * The reply carries recent reports so a lost packet need not lose a radar edge. */
#define KIKI_EXT_IP "192.168.77.1"
#define KIKI_EXT_PORT 48772
#define KIKI_EXT_MAGIC UINT32_C(0x4b455831) /* KEX1 */
#define KIKI_EXT_POLL 1
#define KIKI_EXT_TONE 2
#define KIKI_EXT_SONG 3 /* older extensions ignore it; the main board times out */
/* One-way sound: command = KIKI_EXT_SFX + dash_sfx_t (1..7 -> 16..22). It is NEVER
 * answered: the main board sends it on its poll socket, where a reply would be read as a
 * wrong poll answer. Older extensions drop unknown commands, so it is always safe to send. */
#define KIKI_EXT_SFX 15
#define KIKI_EXT_SFX_FIRST 16
#define KIKI_EXT_SFX_LAST 22
/* One-way speaker volume, answered never (the rule above): command = KIKI_EXT_VOLUME + level,
 * level = percent / KIKI_EXT_VOLUME_STEP (0..20 -> 32..52). Level 10 (50 %) is the original
 * loudness and an extension's setting after boot; the main board repeats its own every few
 * seconds and as soon as it sees a restarted extension. Older extensions drop it. */
#define KIKI_EXT_VOLUME 32
#define KIKI_EXT_VOLUME_STEP 5
#define KIKI_EXT_VOLUME_LEVELS (100 / KIKI_EXT_VOLUME_STEP + 1)
#define KIKI_EXT_VOLUME_LAST (KIKI_EXT_VOLUME + KIKI_EXT_VOLUME_LEVELS - 1)
#define KIKI_EXT_VOLUME_DEFAULT 10
#define KIKI_EXT_RADAR_HISTORY 8
#define KIKI_EXT_NO_SAMPLE UINT32_MAX

typedef struct {
    uint32_t magic, nonce, command;
} kiki_ext_request_t;

typedef struct {
    uint32_t seq, age_ms, distance_cm;
} kiki_ext_radar_t;

typedef struct {
    uint32_t magic, nonce, boot_id, uptime_ms, result;
    uint32_t temp_age_ms, temp_centi, humidity_centi, radar_baud, radar_count;
    kiki_ext_radar_t radar[KIKI_EXT_RADAR_HISTORY];
} kiki_ext_reply_t;

/* Separate messages keep the peripheral protocol compatible with older boards.
 * KEW3 widened the client list; KEW4 added turned-away reports. A peer with
 * another KEW magic simply gets no Wi-Fi status (the main board shows that
 * the firmware differs, from the KEXI message below). */
#define KIKI_EXT_WIFI_MAGIC UINT32_C(0x4b455734) /* KEW4 */
/* Hotspot capacity. One place is kept for the main board the extension learned
 * from authenticated Wi-Fi requests, so other devices get at most CLIENTS - 1. */
#define KIKI_EXT_CLIENTS 5
#define KIKI_EXT_HOSTNAME 64
#define KIKI_EXT_WIFI_AUTH 32

enum {
    KIKI_EXT_WIFI_STATUS = 1,
    KIKI_EXT_WIFI_CHALLENGE,
    KIKI_EXT_WIFI_PAUSE,
    KIKI_EXT_WIFI_RESUME,
};

enum {
    KIKI_EXT_WIFI_LIST = 1 << 0,
    KIKI_EXT_WIFI_UPSTREAM = 1 << 1,
    KIKI_EXT_WIFI_HELD = 1 << 2,
    KIKI_EXT_WIFI_STOPPED = 1 << 3,
    KIKI_EXT_WIFI_MINE = 1 << 4,
    KIKI_EXT_WIFI_ACCEPTED = 1 << 5,
};

typedef struct {
    uint32_t magic, nonce, command;
    uint32_t challenge[2];
    uint8_t auth[KIKI_EXT_WIFI_AUTH];
} kiki_ext_wifi_request_t;

typedef struct {
    uint8_t mac[6];
    char name[KIKI_EXT_HOSTNAME];
} kiki_ext_client_t;

typedef struct {
    uint32_t magic, nonce, flags, count;
    uint32_t challenge[2];
    kiki_ext_client_t clients[KIKI_EXT_CLIENTS];
    uint32_t away_count;  /* devices turned away since the extension booted */
    uint8_t away_mac[6];  /* the latest one */
    uint8_t reserved[2];
    uint8_t auth[KIKI_EXT_WIFI_AUTH];
} kiki_ext_wifi_reply_t;

/* KEXM: Kiki's records on the extension's speaker. Older boards ignore this magic.
 *
 * Status and control over the UDP port above: request = kiki_ext_request_t with
 * KIKI_EXT_MUSIC_MAGIC and a KIKI_EXT_MUSIC_* command, ALWAYS answered with
 * kiki_ext_music_t (unlike KEX1 sounds), so the main board sends it on its own
 * socket and repeats a command until the status agrees. Old extensions drop the
 * magic: no answer means "update the extension".
 *
 * Loading over TCP (KIKI_EXT_MUSIC_PORT), shaped like KEXO: the extension sends a
 * random challenge, the main board a header authenticated with HMAC-SHA256 keyed
 * with the hotspot password over challenge || header, the extension a signed
 * reply. On OK the main board streams exactly `size` bytes (a mono IMA ADPCM WAV,
 * dash_adpcm.h) and the extension starts playing once a second is buffered, then
 * sends a final signed reply after checking the SHA-256. On SAME the extension
 * already holds that song and has started it from the beginning; nothing follows.
 * A new song replaces the one in memory. All words big-endian. */
#define KIKI_EXT_MUSIC_MAGIC UINT32_C(0x4b45584d) /* KEXM */
#define KIKI_EXT_MUSIC_PORT 48774
#define KIKI_EXT_MUSIC_VERSION 1
#define KIKI_EXT_MUSIC_MAX (6u * 1024 * 1024) /* one song in the extension's PSRAM */
#define KIKI_EXT_MUSIC_CHALLENGE 16

enum { /* UDP commands */
    KIKI_EXT_MUSIC_STATUS = 0,
    KIKI_EXT_MUSIC_PAUSE,
    KIKI_EXT_MUSIC_RESUME,
    KIKI_EXT_MUSIC_STOP, /* stops and rewinds; the song stays in memory for SAME */
};

enum { /* kiki_ext_music_t.state */
    KIKI_EXT_MUSIC_IDLE = 0, /* nothing playing (maybe a stopped song in memory) */
    KIKI_EXT_MUSIC_LOADING,  /* waiting for data: starting, or the transfer fell behind */
    KIKI_EXT_MUSIC_PLAYING,
    KIKI_EXT_MUSIC_PAUSED,
    KIKI_EXT_MUSIC_ENDED,    /* played to the end; still in memory */
    KIKI_EXT_MUSIC_ERROR,    /* transfer failed or the hash did not match; memory freed */
};

enum { /* load replies */
    KIKI_EXT_MUSIC_OK = 0,
    KIKI_EXT_MUSIC_BAD_AUTH,
    KIKI_EXT_MUSIC_BAD_FILE, /* size out of range or not a playable WAV */
    KIKI_EXT_MUSIC_SAME,
    KIKI_EXT_MUSIC_NO_MEMORY,
    KIKI_EXT_MUSIC_HASH,
    KIKI_EXT_MUSIC_TIMEOUT,
    KIKI_EXT_MUSIC_UPDATING,
    KIKI_EXT_MUSIC_HASH_ENGINE, /* SHA-256 could not run */
};

typedef struct {
    uint32_t magic, nonce, state;
    uint32_t pos_ms, dur_ms;   /* position and length of the song in memory */
    uint32_t loaded, size;     /* bytes received of the song in memory */
    uint8_t id[8];             /* first 8 bytes of its SHA-256 = the hub's track id; 0 = none */
} kiki_ext_music_t;

typedef struct {
    uint32_t magic, version, size, reserved;
    uint8_t sha256[32];
    uint8_t auth[KIKI_EXT_WIFI_AUTH];
} kiki_ext_music_header_t;

typedef struct {
    uint32_t magic, status;
    uint8_t auth[KIKI_EXT_WIFI_AUTH];
} kiki_ext_music_reply_t;

typedef struct {
    uint8_t challenge[KIKI_EXT_MUSIC_CHALLENGE];
    kiki_ext_music_header_t header;
} kiki_ext_music_header_auth_t;

typedef struct {
    uint8_t challenge[KIKI_EXT_MUSIC_CHALLENGE];
    kiki_ext_music_reply_t reply;
} kiki_ext_music_reply_auth_t;

/* ------------------------------------------------------------------------
 * NEVER CHANGE THE TWO MESSAGES BELOW. Any main board must be able to tell
 * which firmware any extension runs, and to update it, whatever KEW magic
 * either side speaks. Extend only through new magics.
 * ------------------------------------------------------------------------ */

/* KEXI: version info over the UDP port above. Request = kiki_ext_request_t
 * with this magic and command 0. Public, so not authenticated. */
#define KIKI_EXT_INFO_MAGIC UINT32_C(0x4b455849) /* KEXI */
#define KIKI_EXT_INFO_VERSION 1
#define KIKI_EXT_INFO_VERIFIED (1u << 0) /* running image confirmed (not pending verify) */

enum { /* last relayed update, as the extension saw it */
    KIKI_EXT_LAST_NONE = 0,
    KIKI_EXT_LAST_PENDING, /* new image written, boot check not finished */
    KIKI_EXT_LAST_OK,
    KIKI_EXT_LAST_ROLLED_BACK,
};

typedef struct {
    uint32_t magic, nonce, info_version;
    uint32_t wifi_magic;  /* KEW magic this firmware speaks */
    uint32_t ota_version; /* KEXO version it accepts */
    uint32_t boot_id, flags, last_ota;
    uint8_t mac[6], reserved[2]; /* Wi-Fi station MAC = hub device id */
    uint8_t elf_sha256[32];      /* running image */
    uint8_t last_target[32];     /* image of the last relayed update */
    char version[32];            /* app descriptor version, "ext1-..." */
    char slot[8];                /* "ota_0" / "ota_1" */
} kiki_ext_info_t;

/* KEXO: image transfer over TCP. The extension sends a random challenge; the
 * main board answers with a header authenticated by HMAC-SHA256 keyed with the
 * hotspot password over challenge || header (without auth). The extension
 * replies (same HMAC over challenge || reply without auth), then the main
 * board streams exactly `size` bytes and the extension sends a final reply
 * before it reboots into the new image. All words big-endian. */
#define KIKI_EXT_OTA_PORT 48773
#define KIKI_EXT_OTA_MAGIC UINT32_C(0x4b45584f) /* KEXO */
#define KIKI_EXT_OTA_VERSION 1
#define KIKI_EXT_OTA_CHALLENGE 16

enum {
    KIKI_EXT_OTA_OK = 0,
    KIKI_EXT_OTA_BAD_AUTH,
    KIKI_EXT_OTA_BAD_IMAGE, /* size, project, version prefix or ELF mismatch */
    KIKI_EXT_OTA_SAME,      /* already running this image */
    KIKI_EXT_OTA_BUSY,      /* still checking a previous update */
    KIKI_EXT_OTA_FLASH,
    KIKI_EXT_OTA_HASH,
    KIKI_EXT_OTA_TIMEOUT,
};

typedef struct {
    uint32_t magic, version, size, reserved;
    uint8_t sha256[32], elf_sha256[32];
    uint8_t auth[KIKI_EXT_WIFI_AUTH];
} kiki_ext_ota_header_t;

typedef struct {
    uint32_t magic, status;
    uint8_t auth[KIKI_EXT_WIFI_AUTH];
} kiki_ext_ota_reply_t;

/* What the HMACs cover: the challenge, then the message without its tag. */
typedef struct {
    uint8_t challenge[KIKI_EXT_OTA_CHALLENGE];
    kiki_ext_ota_header_t header;
} kiki_ext_ota_header_auth_t;

typedef struct {
    uint8_t challenge[KIKI_EXT_OTA_CHALLENGE];
    kiki_ext_ota_reply_t reply;
} kiki_ext_ota_reply_auth_t;
