// config_json.h -- JSON <-> config model conversion (cJSON).
// Works on the host (unit tests) and on the device alike.
#ifndef CONFIG_JSON_H
#define CONFIG_JSON_H

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "config_model.h"

// Serialize the full configuration for internal persistence (caller frees).
cJSON *config_to_json(const app_config_t *c);
// Serialize configuration for the authenticated API without any password values.
cJSON *config_to_public_json(const app_config_t *c);
// Serialize only the watchdog portion.
cJSON *watchdog_to_json(const watchdog_config_t *w);

// Overlay a JSON object onto `c`. Missing fields keep their current value.
// Returns false and fills `err` on invalid content.
bool config_from_json(const cJSON *in, app_config_t *c, char *err, size_t err_len);
// Same, restricted to the watchdog portion.
bool watchdog_from_json(const cJSON *in, watchdog_config_t *w, char *err, size_t err_len);

#endif /* CONFIG_JSON_H */
