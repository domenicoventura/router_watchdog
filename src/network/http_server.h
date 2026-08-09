// http_server.h -- HTTPS REST API. One task handles all requests; handlers are
// fast (JSON) except OTA, which streams in bounded chunks. Sensitive routes
// require HTTP Basic auth inside TLS.
#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#include <stdbool.h>
#include <stddef.h>

#include "esp_https_server.h"

#include "app/app_control.h"
#include "security/tls_credentials.h"

typedef struct {
  httpd_handle_t server;
  char user[32];
  char pass[64];
  // OTA upload in progress. Written by the OTA handler (httpd task), polled
  // by the control task; volatile documents the cross-task intent.
  volatile bool maintenance;
  bool tls_ready;
} http_server_t;

void http_server_init(http_server_t *s, app_t *app, const tls_credentials_t *credentials);
void http_server_set_auth(http_server_t *s, const char *user, const char *pass);
bool http_server_maintenance(const http_server_t *s);
http_server_t *http_server_get(void);

// Helpers shared with the app handlers.
bool http_auth_ok(httpd_req_t *req, const char *user, const char *pass);
esp_err_t http_respond(httpd_req_t *req, int code, const char *content_type,
                       const char *body);

#endif /* HTTP_SERVER_H */
