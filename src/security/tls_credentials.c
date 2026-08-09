#include "tls_credentials.h"

#include <esp_mac.h>
#include <esp_random.h>
#include <mbedtls/ecp.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509.h>
#include <mbedtls/x509_crt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage/config_store.h"

static int random_bytes(void *ctx, unsigned char *out, size_t len);

static bool valid_loaded(const tls_credentials_t *c) {
  if (c == NULL || c->cert_pem == NULL || c->key_pem == NULL ||
      c->cert_len == 0 || c->key_len == 0) return false;

  mbedtls_x509_crt cert;
  mbedtls_pk_context key;
  mbedtls_x509_crt_init(&cert);
  mbedtls_pk_init(&key);
  int rc = mbedtls_x509_crt_parse(&cert, (const unsigned char *)c->cert_pem,
                                  c->cert_len + 1);
  if (rc == 0) {
    rc = mbedtls_pk_parse_key(&key, (const unsigned char *)c->key_pem,
                              c->key_len + 1, NULL, 0, NULL, NULL);
  }
  if (rc == 0) rc = mbedtls_pk_check_pair(&cert.pk, &key, random_bytes, NULL);
  mbedtls_pk_free(&key);
  mbedtls_x509_crt_free(&cert);
  return rc == 0;
}

static int random_bytes(void *ctx, unsigned char *out, size_t len) {
  (void)ctx;
  while (len > 0) {
    uint32_t value = esp_random();
    size_t n = len < sizeof(value) ? len : sizeof(value);
    memcpy(out, &value, n);
    out += n;
    len -= n;
  }
  return 0;
}

static void clear_credentials(tls_credentials_t *c) {
  if (c == NULL) return;
  if (c->key_pem != NULL) {
    memset(c->key_pem, 0, c->key_len);
    free(c->key_pem);
  }
  if (c->cert_pem != NULL) free(c->cert_pem);
  memset(c, 0, sizeof(*c));
}

static bool make_identity(char *hostname, size_t hostname_len) {
  uint8_t mac[6];
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) return false;
  snprintf(hostname, hostname_len,
           "network-recovery-%02x%02x%02x%02x%02x%02x.local",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return true;
}

static int write_certificate(unsigned char *out, size_t out_len,
                             mbedtls_pk_context *key, const char *hostname) {
  mbedtls_x509write_cert crt;
  unsigned char serial_bytes[16];
  unsigned char ip_address[4] = {192, 168, 4, 1};
  mbedtls_x509_san_list dns_san;
  mbedtls_x509_san_list ip_san;
  memset(&dns_san, 0, sizeof(dns_san));
  memset(&ip_san, 0, sizeof(ip_san));
  memset(serial_bytes, 0, sizeof(serial_bytes));
  random_bytes(NULL, serial_bytes, sizeof(serial_bytes));
  serial_bytes[0] &= 0x7f;
  if (serial_bytes[0] == 0) serial_bytes[0] = 1;

  mbedtls_x509write_crt_init(&crt);
  int rc = mbedtls_x509write_crt_set_serial_raw(&crt, serial_bytes, sizeof(serial_bytes));
  if (rc == 0) mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
  if (rc == 0) mbedtls_x509write_crt_set_subject_key(&crt, key);
  if (rc == 0) mbedtls_x509write_crt_set_issuer_key(&crt, key);
  if (rc == 0) rc = mbedtls_x509write_crt_set_subject_name(&crt, "CN=Network Recovery");
  if (rc == 0) rc = mbedtls_x509write_crt_set_issuer_name(&crt, "CN=Network Recovery");
  if (rc == 0) rc = mbedtls_x509write_crt_set_validity(&crt, "20200101000000", "20491231235959");

  dns_san.node.type = MBEDTLS_X509_SAN_DNS_NAME;
  dns_san.node.san.unstructured_name.p = (unsigned char *)hostname;
  dns_san.node.san.unstructured_name.len = strlen(hostname);
  dns_san.next = &ip_san;
  ip_san.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
  ip_san.node.san.unstructured_name.p = ip_address;
  ip_san.node.san.unstructured_name.len = sizeof(ip_address);
  if (rc == 0) rc = mbedtls_x509write_crt_set_subject_alternative_name(&crt, &dns_san);
  if (rc == 0) rc = mbedtls_x509write_crt_set_key_usage(
      &crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE | MBEDTLS_X509_KU_KEY_ENCIPHERMENT);
  if (rc == 0) rc = mbedtls_x509write_crt_set_ns_cert_type(&crt, MBEDTLS_X509_NS_CERT_TYPE_SSL_SERVER);
  if (rc == 0) rc = mbedtls_x509write_crt_pem(&crt, out, out_len, random_bytes, NULL);

  mbedtls_x509write_crt_free(&crt);
  return rc;
}

static esp_err_t generate_credentials(tls_credentials_t *out) {
  char hostname[128];
  if (!make_identity(hostname, sizeof(hostname))) return ESP_FAIL;

  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  int rc = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
  if (rc == 0) {
    rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key),
                             random_bytes, NULL);
  }

  char *key_pem = calloc(1, 2048);
  char *cert_pem = calloc(1, 4096);
  if (key_pem == NULL || cert_pem == NULL) {
    if (key_pem != NULL) {
      memset(key_pem, 0, 2048);
      free(key_pem);
    }
    free(cert_pem);
    mbedtls_pk_free(&key);
    return ESP_ERR_NO_MEM;
  }
  if (rc == 0) rc = mbedtls_pk_write_key_pem(&key, (unsigned char *)key_pem, 2048);
  if (rc == 0) rc = write_certificate((unsigned char *)cert_pem, 4096, &key, hostname);
  mbedtls_pk_free(&key);
  if (rc != 0) {
    memset(key_pem, 0, 2048);
    free(key_pem);
    free(cert_pem);
    return ESP_FAIL;
  }

  size_t key_len = strlen(key_pem);
  size_t cert_len = strlen(cert_pem);
  tls_credentials_t generated = {
      .cert_pem = cert_pem,
      .cert_len = cert_len,
      .key_pem = key_pem,
      .key_len = key_len,
  };
  if (!valid_loaded(&generated)) {
    clear_credentials(&generated);
    return ESP_FAIL;
  }
  *out = generated;
  return ESP_OK;
}

esp_err_t tls_credentials_load_or_generate(tls_credentials_t *credentials) {
  if (credentials == NULL) return ESP_ERR_INVALID_ARG;
  memset(credentials, 0, sizeof(*credentials));

  char *cert = NULL;
  char *key = NULL;
  size_t cert_len = 0;
  size_t key_len = 0;
  if (config_store_tls_load(&cert, &cert_len, &key, &key_len)) {
    credentials->cert_pem = cert;
    credentials->cert_len = cert_len;
    credentials->key_pem = key;
    credentials->key_len = key_len;
    if (valid_loaded(credentials)) return ESP_OK;
    clear_credentials(credentials);
    config_store_tls_clear();
  }

  esp_err_t err = generate_credentials(credentials);
  if (err != ESP_OK) return err;
  if (!config_store_tls_save(credentials->cert_pem, credentials->cert_len,
                             credentials->key_pem, credentials->key_len)) {
    clear_credentials(credentials);
    return ESP_FAIL;
  }
  return ESP_OK;
}

void tls_credentials_free(tls_credentials_t *credentials) { clear_credentials(credentials); }
