// mqtt_payload.c -- serialize log events into MQTT JSON payloads (C).
#include "mqtt_payload.h"

#include <stdio.h>

static const char HEX[] = "0123456789abcdef";

bool mqtt_event_to_json(const log_event_t *e, char *out, size_t out_cap) {
  if (out == NULL || out_cap == 0) return false;

  // Prefix with the event type. If the type string alone does not fit we can
  // never produce a valid payload: write an empty string and report failure.
  int n = snprintf(out, out_cap, "{\"type\":\"%s\",\"msg\":\"", event_type_to_str(e->type));
  if (n < 0 || (size_t)n >= out_cap) {
    out[0] = '\0';
    return false;
  }
  size_t o = (size_t)n;

  // Escaped message body. Worst escape is \u00XX (6 chars); keep 2 bytes of
  // slack for the closing quote and a few tail bytes, otherwise we truncate.
  for (const unsigned char *p = (const unsigned char *)e->message;
       *p != '\0' && o + 8 < out_cap; p++) {
    switch (*p) {
      case '"':  out[o++] = '\\'; out[o++] = '"';  break;
      case '\\': out[o++] = '\\'; out[o++] = '\\'; break;
      case '\n': out[o++] = '\\'; out[o++] = 'n';  break;
      case '\r': out[o++] = '\\'; out[o++] = 'r';  break;
      case '\t': out[o++] = '\\'; out[o++] = 't';  break;
      case '\b': out[o++] = '\\'; out[o++] = 'b';  break;
      case '\f': out[o++] = '\\'; out[o++] = 'f';  break;
      default:
        if (*p < 0x20) {
          if (o + 6 >= out_cap) break;  // not enough room for the escape
          out[o++] = '\\';
          out[o++] = 'u';
          out[o++] = '0';
          out[o++] = '0';
          out[o++] = HEX[*p >> 4];
          out[o++] = HEX[*p & 0x0f];
        } else {
          out[o++] = (char)*p;
        }
        break;
    }
  }

  if (o + 1 >= out_cap) {  // no room for the closing quote
    out[out_cap - 1] = '\0';
    return false;
  }
  out[o++] = '"';

  int t = snprintf(out + o, out_cap - o, ",\"uptime_ms\":%lu,\"wall_time\":%lu}",
                   (unsigned long)e->uptime_ms, (unsigned long)e->wall_time);
  if (t < 0 || (size_t)t >= out_cap - o) return false;  // tail truncated
  return true;
}