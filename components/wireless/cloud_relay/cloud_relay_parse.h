/*
 * =============================================================================
 * FILE:        cloud_relay_parse.h
 * COMPONENT:   cloud_relay
 * DESCRIPTION: Parsing for the gateway relay batch. No ESP-IDF, on purpose.
 * =============================================================================
 *
 * The cloud answers GET /gateway/pending with:
 *
 *   {"commands":[{"uid":"smartyy-ab12","protocol_uid":257,"cmd":"ON",
 *                 "params":{}},
 *                {"uid":"smartyy-cd34","protocol_uid":258,
 *                 "cmd":"SET_BRIGHTNESS","params":{"brightness":40}},
 *                {"uid":"smartyy-ef56","protocol_uid":259,"cmd":"SET_RGB",
 *                 "params":{"r":255,"g":64,"b":0}}],
 *    "truncated":false}
 *
 * `protocol_uid` is the address to send to. It is in the message because the
 * claim went through a controller, which is the only thing that ever knows
 * both identifiers — so the gateway needs no mapping table of its own.
 *
 * This header turns that into RelayCommand structs, and turns a command name
 * into a protocol function code. Both are pure functions over buffers, which
 * is what makes them testable on the host — and they are the only part of the
 * relay where a bug would be subtle rather than obvious.
 *
 * WHY A HAND-ROLLED PARSER
 * ------------------------
 * cJSON is available in ESP-IDF and would be the obvious choice. It is not
 * used here because this runs on a fixed, known shape from our own server,
 * the alternative is ~120 lines, and it avoids allocating for every poll on a
 * device that is also driving five displays. The shape is pinned by the
 * server's response_model and by tests on both sides.
 * =============================================================================
 */

#ifndef CLOUD_RELAY_PARSE_H
#define CLOUD_RELAY_PARSE_H

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

/** Most commands accepted from one poll. Matches the server's MAX_RELAY_BATCH. */
#define RELAY_MAX_COMMANDS 64

/** Cloud device UIDs look like "smartyy-ab12cd34ef". */
#define RELAY_UID_LEN 40
#define RELAY_CMD_LEN 24

/** One command, as it arrived from the cloud. */
struct RelayCommand {
    char uid[RELAY_UID_LEN] = {0};  ///< Cloud UID, for logging.
    uint16_t protocol_uid   = 0;    ///< Wireless address to send to.
    char cmd[RELAY_CMD_LEN] = {0};  ///< Command name, e.g. "SET_BRIGHTNESS".

    /*
     * Command parameters. -1 means the field was absent, which is why these
     * are signed even though every one of them is a 0-255 or 0-100 quantity on
     * the wire: a light told to go to brightness 0 and a light told nothing at
     * all are different instructions, and 0 cannot mean both.
     */
    int32_t brightness = -1;  ///< params.brightness, 0-100
    int32_t position   = -1;  ///< params.position, 0-100 (blinds)
    int32_t speed      = -1;  ///< params.speed, 0-255 (fans)
    int32_t r          = -1;  ///< params.r, 0-255
    int32_t g          = -1;  ///< params.g, 0-255
    int32_t b          = -1;  ///< params.b, 0-255
};

/**
 * @brief Copy the value of a JSON string field into @p out.
 *
 * Scans from @p json for `"key":"value"`. Returns false if absent, so a
 * missing field is distinguishable from an empty one.
 */
inline bool relayFindString(const char* json, const char* key, char* out, size_t out_len) {
    if (json == nullptr || key == nullptr || out == nullptr || out_len == 0) {
        return false;
    }
    out[0] = '\0';

    char needle[32];
    const int n = snprintf(needle, sizeof(needle), "\"%s\":\"", key);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(needle)) {
        return false;
    }

    const char* at = strstr(json, needle);
    if (at == nullptr) {
        return false;
    }
    at += n;

    size_t i = 0;
    while (*at != '\0' && *at != '"' && i + 1 < out_len) {
        /* The server never emits escapes in a uid or a command name, but a
         * backslash must not be allowed to run past the closing quote. */
        if (*at == '\\') {
            at++;
            if (*at == '\0') {
                break;
            }
        }
        out[i++] = *at++;
    }
    out[i] = '\0';
    return true;
}

/**
 * @brief Read an integer JSON field, or @p fallback if it is absent.
 */
inline int32_t relayFindInt(const char* json, const char* key, int32_t fallback) {
    if (json == nullptr || key == nullptr) {
        return fallback;
    }
    char needle[32];
    const int n = snprintf(needle, sizeof(needle), "\"%s\":", key);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(needle)) {
        return fallback;
    }
    const char* at = strstr(json, needle);
    if (at == nullptr) {
        return fallback;
    }
    at += n;
    while (*at == ' ') {
        at++;
    }
    if (*at != '-' && (*at < '0' || *at > '9')) {
        return fallback;
    }
    return static_cast<int32_t>(strtol(at, nullptr, 10));
}

/**
 * @brief Parse a relay batch into @p out.
 *
 * @param json  Response body, null-terminated.
 * @param out   Destination array.
 * @param max   Its capacity.
 * @return Commands parsed. Zero for an empty batch or malformed input — a
 *         gateway that cannot understand the reply must relay nothing rather
 *         than guess.
 */
inline uint8_t relayParseBatch(const char* json, RelayCommand* out, uint8_t max) {
    if (json == nullptr || out == nullptr || max == 0) {
        return 0;
    }

    const char* list = strstr(json, "\"commands\"");
    if (list == nullptr) {
        return 0;
    }
    list = strchr(list, '[');
    if (list == nullptr) {
        return 0;
    }

    uint8_t count      = 0;
    const char* cursor = list;

    while (count < max) {
        /* Each element starts at the next '{' before the array closes. */
        const char* open = strchr(cursor, '{');
        if (open == nullptr) {
            break;
        }
        const char* close = strchr(open, '}');
        if (close == nullptr) {
            break;
        }

        /* params is a nested object, so the first '}' may close it rather than
         * the element. Take the last '}' before the next element instead. */
        const char* next_open   = strchr(close, '{');
        const char* element_end = close;
        while (true) {
            const char* later = strchr(element_end + 1, '}');
            if (later == nullptr) {
                break;
            }
            if (next_open != nullptr && later > next_open) {
                break;
            }
            element_end = later;
        }

        const size_t len = static_cast<size_t>(element_end - open) + 1;
        char element[320];
        if (len >= sizeof(element)) {
            break; /* implausible for our own server; refuse rather than truncate */
        }
        memcpy(element, open, len);
        element[len] = '\0';

        RelayCommand parsed;
        const int32_t protocol_uid = relayFindInt(element, "protocol_uid", -1);

        /*
         * No address means nothing to send to. The server does not emit these
         * — it skips unlinked devices — but a gateway that guesses an address
         * would operate the wrong device, so refuse rather than assume.
         */
        if (relayFindString(element, "uid", parsed.uid, sizeof(parsed.uid)) &&
            relayFindString(element, "cmd", parsed.cmd, sizeof(parsed.cmd)) &&
            parsed.uid[0] != '\0' && parsed.cmd[0] != '\0' && protocol_uid > 0 &&
            protocol_uid <= 0xFFFF) {
            parsed.protocol_uid = static_cast<uint16_t>(protocol_uid);
            parsed.brightness   = relayFindInt(element, "brightness", -1);
            parsed.position     = relayFindInt(element, "position", -1);
            parsed.speed        = relayFindInt(element, "speed", -1);
            parsed.r            = relayFindInt(element, "r", -1);
            parsed.g            = relayFindInt(element, "g", -1);
            parsed.b            = relayFindInt(element, "b", -1);
            out[count++]        = parsed;
        }

        cursor = element_end + 1;

        /* Stop at the end of the array rather than wandering into the rest of
         * the document — "truncated":false lives after it. */
        const char* array_end = strchr(cursor, ']');
        const char* another   = strchr(cursor, '{');
        if (array_end != nullptr && (another == nullptr || array_end < another)) {
            break;
        }
    }

    return count;
}

/** @brief Was the batch cut short server-side? Poll again immediately if so. */
inline bool relayBatchTruncated(const char* json) {
    if (json == nullptr) {
        return false;
    }
    const char* at = strstr(json, "\"truncated\"");
    if (at == nullptr) {
        return false;
    }
    return strstr(at, "true") != nullptr && (strstr(at, "true") < at + 20);
}

#endif /* CLOUD_RELAY_PARSE_H */
