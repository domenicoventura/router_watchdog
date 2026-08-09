// tls_credentials.h -- per-device HTTPS certificate and private key.
#ifndef TLS_CREDENTIALS_H
#define TLS_CREDENTIALS_H

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

typedef struct {
  char *cert_pem;
  size_t cert_len;
  char *key_pem;
  size_t key_len;
} tls_credentials_t;

esp_err_t tls_credentials_load_or_generate(tls_credentials_t *credentials);
void tls_credentials_free(tls_credentials_t *credentials);

#endif /* TLS_CREDENTIALS_H */
