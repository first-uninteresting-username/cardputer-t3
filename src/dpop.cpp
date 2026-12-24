#include "dpop.h"

#include <Preferences.h>
#include <esp_random.h>
#include <psa/crypto.h>

namespace dpop {
namespace {
psa_key_id_t key = 0;
uint8_t pub[65];

std::string b64url(const uint8_t* d, size_t n) {
  static const char* a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string o;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    o += a[v >> 18];
    o += a[v >> 12 & 63];
    if (i + 1 < n) o += a[v >> 6 & 63];
    if (i + 2 < n) o += a[v & 63];
  }
  return o;
}
std::string b64url(const std::string& s) { return b64url((const uint8_t*)s.data(), s.size()); }

psa_key_attributes_t attributes() {
  psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
  psa_set_key_bits(&a, 256);
  psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_EXPORT);
  psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
  return a;
}

bool load(bool fresh) {
  if (psa_crypto_init() != PSA_SUCCESS) return false;
  if (key) psa_destroy_key(key);
  key = 0;
  Preferences prefs;
  if (!prefs.begin("t3", false)) return false;
  psa_key_attributes_t a = attributes();
  uint8_t d[32];
  size_t n = 0;
  bool ok = !fresh && prefs.getBytes("key", d, 32) == 32 && psa_import_key(&a, d, 32, &key) == PSA_SUCCESS;
  if (!ok) {
    ok = psa_generate_key(&a, &key) == PSA_SUCCESS && psa_export_key(key, d, 32, &n) == PSA_SUCCESS &&
         n == 32 && prefs.putBytes("key", d, 32) == 32;
  }
  prefs.end();
  memset(d, 0, sizeof d);
  return ok && psa_export_public_key(key, pub, sizeof pub, &n) == PSA_SUCCESS && n == 65;
}
}  // namespace

bool begin() { return load(false); }
bool rotate() { return load(true); }

std::string proof(const char* method, const std::string& url, uint32_t now, const std::string& token) {
  uint8_t id[16];
  esp_fill_random(id, sizeof id);
  std::string claims = std::string("{\"htm\":\"") + method + "\",\"htu\":\"" + url + "\",\"jti\":\"" +
                       b64url(id, sizeof id) + "\",\"iat\":" + std::to_string(now);
  size_t n = 0;
  if (!token.empty()) {
    uint8_t hash[32];
    if (psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t*)token.data(), token.size(), hash, 32, &n) != PSA_SUCCESS)
      return "";
    claims += ",\"ath\":\"" + b64url(hash, 32) + "\"";
  }
  claims += "}";
  std::string head = "{\"typ\":\"dpop+jwt\",\"alg\":\"ES256\",\"jwk\":{\"kty\":\"EC\",\"crv\":\"P-256\",\"x\":\"" +
                     b64url(pub + 1, 32) + "\",\"y\":\"" + b64url(pub + 33, 32) + "\"}}";
  std::string input = b64url(head) + "." + b64url(claims);
  uint8_t sig[64];
  if (psa_sign_message(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), (const uint8_t*)input.data(), input.size(), sig,
                       sizeof sig, &n) != PSA_SUCCESS)
    return "";
  return input + "." + b64url(sig, n);
}
}  // namespace dpop
