#include "upload_manager.h"
#include "app_time.h"
#include "config.h"
#include "storage_manager.h"
#include "wifi_manager.h"

#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "psa/crypto.h"

static const char* TAG = "upload_mgr";

std::vector<std::string> UploadManager::uploadedDirectories;
uint32_t UploadManager::totalUploaded = 0;
uint32_t UploadManager::totalFailed = 0;

std::string UploadManager::toHexLower(const uint8_t* data, size_t len) {
    static const char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; i++) {
        out.push_back(hex[(data[i] >> 4) & 0x0F]);
        out.push_back(hex[data[i] & 0x0F]);
    }
    return out;
}

bool UploadManager::sha256Hex(const uint8_t* data, size_t len, std::string& outHex) {
    uint8_t digest[32];
    size_t digest_len = 0;
    psa_status_t st = psa_hash_compute(PSA_ALG_SHA_256, data, len, digest, sizeof(digest), &digest_len);
    if (st != PSA_SUCCESS || digest_len != 32) return false;
    outHex = toHexLower(digest, 32);
    return true;
}

bool UploadManager::computeFileSha256Hex(const std::string& fullPath, std::string& outHex, size_t& outSize) {
    outSize = 0;
    FILE* f = fopen(fullPath.c_str(), "rb");
    if (!f) return false;

    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    if (psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        fclose(f);
        return false;
    }

    uint8_t buf[2048];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        outSize += n;
        if (psa_hash_update(&op, buf, n) != PSA_SUCCESS) {
            psa_hash_abort(&op);
            fclose(f);
            return false;
        }
    }
    fclose(f);

    uint8_t digest[32];
    size_t digest_len = 0;
    psa_status_t st = psa_hash_finish(&op, digest, sizeof(digest), &digest_len);
    if (st != PSA_SUCCESS || digest_len != 32) return false;

    outHex = toHexLower(digest, 32);
    return true;
}

bool UploadManager::hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* msg, size_t msgLen, uint8_t out[32]) {
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));

    psa_key_id_t key_id = 0;
    if (psa_import_key(&attr, key, keyLen, &key_id) != PSA_SUCCESS) {
        return false;
    }

    size_t mac_len = 0;
    psa_status_t st = psa_mac_compute(key_id, PSA_ALG_HMAC(PSA_ALG_SHA_256), msg, msgLen, out, 32, &mac_len);
    psa_destroy_key(key_id);
    return (st == PSA_SUCCESS && mac_len == 32);
}

std::string UploadManager::buildSigV4AuthHeader(
    const std::string& method,
    const std::string& canonicalUri,
    const std::string& host,
    const std::string& payloadHashHex,
    const std::string& amzDate,
    const std::string& dateStamp
) {
    const std::string signedHeaders = "host;x-amz-content-sha256;x-amz-date";
    const std::string canonicalHeaders =
        "host:" + host + "\n" +
        "x-amz-content-sha256:" + payloadHashHex + "\n" +
        "x-amz-date:" + amzDate + "\n";

    const std::string canonicalRequest =
        method + "\n" +
        canonicalUri + "\n" +
        "\n" + // empty query string
        canonicalHeaders + "\n" +
        signedHeaders + "\n" +
        payloadHashHex;

    std::string canonicalReqHash;
    if (!sha256Hex(reinterpret_cast<const uint8_t*>(canonicalRequest.data()),
                   canonicalRequest.size(), canonicalReqHash)) {
        return "";
    }

    const std::string credentialScope = dateStamp + "/" + Config::s3.region + "/s3/aws4_request";
    const std::string stringToSign =
        "AWS4-HMAC-SHA256\n" +
        amzDate + "\n" +
        credentialScope + "\n" +
        canonicalReqHash;

    std::string kSecret = "AWS4" + Config::s3.secret_key;
    uint8_t kDate[32], kRegion[32], kService[32], kSigning[32], sig[32];
    const char* service = "s3";
    const char* aws4_req = "aws4_request";

    if (!hmacSha256(reinterpret_cast<const uint8_t*>(kSecret.data()), kSecret.size(),
                    reinterpret_cast<const uint8_t*>(dateStamp.data()), dateStamp.size(), kDate) ||
        !hmacSha256(kDate, 32, reinterpret_cast<const uint8_t*>(Config::s3.region.data()),
                    Config::s3.region.size(), kRegion) ||
        !hmacSha256(kRegion, 32, reinterpret_cast<const uint8_t*>(service), 2, kService) ||
        !hmacSha256(kService, 32, reinterpret_cast<const uint8_t*>(aws4_req), 12, kSigning) ||
        !hmacSha256(kSigning, 32, reinterpret_cast<const uint8_t*>(stringToSign.data()),
                    stringToSign.size(), sig)) {
        return "";
    }

    return "AWS4-HMAC-SHA256 Credential=" + Config::s3.access_key + "/" + credentialScope +
           ", SignedHeaders=" + signedHeaders +
           ", Signature=" + toHexLower(sig, 32);
}

void UploadManager::loadTracking() {
    uploadedDirectories.clear();
    if (!StorageManager::isMounted() || !StorageManager::exists(Config::storage.UPLOAD_TRACKING_FILE)) {
        return;
    }

    std::vector<uint8_t> raw;
    if (!StorageManager::readFileAtomic(Config::storage.UPLOAD_TRACKING_FILE, raw)) return;

    std::string content(raw.begin(), raw.end());
    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        std::string line = (nl == std::string::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) uploadedDirectories.push_back(line);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    ESP_LOGI(TAG, "Loaded %u uploaded directory records", (unsigned)uploadedDirectories.size());
}

void UploadManager::saveTracking() {
    if (!StorageManager::isMounted()) return;
    std::string out;
    for (const auto& d : uploadedDirectories) {
        out += d + "\n";
    }
    StorageManager::writeFileAtomic(
        Config::storage.UPLOAD_TRACKING_FILE,
        reinterpret_cast<const uint8_t*>(out.data()),
        out.size()
    );
}

bool UploadManager::isDirectoryUploaded(const std::string& directory) {
    return std::find(uploadedDirectories.begin(), uploadedDirectories.end(), directory) !=
           uploadedDirectories.end();
}

void UploadManager::markDirectoryAsUploaded(const std::string& directory) {
    if (!isDirectoryUploaded(directory)) {
        uploadedDirectories.push_back(directory);
        saveTracking();
        totalUploaded++;
    }
}

void UploadManager::removeFromTracking(const std::string& directory) {
    uploadedDirectories.erase(
        std::remove(uploadedDirectories.begin(), uploadedDirectories.end(), directory),
        uploadedDirectories.end());
    saveTracking();
}

std::string UploadManager::extractName(const std::string& path) {
    size_t slash = path.find_last_of('/');
    return (slash == std::string::npos) ? path : path.substr(slash + 1);
}

void UploadManager::uploadPendingDirectories() {
    if (!WiFiManager::isConnected()) {
        ESP_LOGW(TAG, "Cannot upload: WiFi not connected");
        return;
    }
    if (Config::s3.bucket.empty() || Config::s3.access_key.empty() || Config::s3.secret_key.empty()) {
        ESP_LOGW(TAG, "Cannot upload: S3 credentials not configured");
        return;
    }
    if (!WiFiManager::isTimeSynchronized()) {
        ESP_LOGW(TAG, "Cannot upload: system clock not synced (required for AWS SigV4)");
        return;
    }

    auto allDirs = StorageManager::getCaptureDirectories();
    for (const auto& dir : allDirs) {
        if (isDirectoryUploaded(dir)) continue;

        bool ok = false;
        for (size_t attempt = 0; attempt < Config::s3.MAX_UPLOAD_RETRIES; attempt++) {
            if (uploadDirectory(dir)) {
                markDirectoryAsUploaded(dir);
                ok = true;
                if (Config::upload.DELETE_AFTER_UPLOAD) {
                    StorageManager::removeDirectoryRecursively(dir);
                }
                break;
            }
            uint32_t backoff = std::min<uint32_t>((1U << attempt) * 1000U, 30000U);
            ESP_LOGW(TAG, "Upload of %s failed (attempt %u/%u); retrying in %lu ms",
                     dir.c_str(), (unsigned)(attempt + 1), (unsigned)Config::s3.MAX_UPLOAD_RETRIES,
                     (unsigned long)backoff);
            app_delay_ms(backoff);
        }
        if (!ok) totalFailed++;
    }
}

bool UploadManager::uploadDirectory(const std::string& directoryPath) {
    auto files = StorageManager::listDirectory(directoryPath);
    int attempted = 0;
    int succeeded = 0;
    for (const auto& f : files) {
        if (f.size() > 4 && (f.compare(f.size() - 4, 4, ".jpg") == 0 ||
                             f.compare(f.size() - 5, 5, ".json") == 0)) {
            attempted++;
            if (uploadFile(f, directoryPath)) {
                succeeded++;
            }
        }
    }
    return attempted > 0 && succeeded == attempted;
}

bool UploadManager::uploadFile(const std::string& filePath, const std::string& directoryPath) {
    std::string full = StorageManager::fullPath(filePath);
    std::string payloadHash;
    size_t fileSize = 0;
    if (!computeFileSha256Hex(full, payloadHash, fileSize)) {
        ESP_LOGE(TAG, "Failed to hash %s", full.c_str());
        return false;
    }

    std::string s3Key = extractName(directoryPath) + "/" + extractName(filePath);
    std::string canonicalUri = "/" + s3Key;
    std::string host = Config::s3.bucket + ".s3." + Config::s3.region + ".amazonaws.com";
    std::string url = "https://" + host + canonicalUri;

    time_t now = time(nullptr);
    struct tm tm_utc = {};
    gmtime_r(&now, &tm_utc);
    char amzDate[20];
    char dateStamp[12];
    strftime(amzDate, sizeof(amzDate), "%Y%m%dT%H%M%SZ", &tm_utc);
    strftime(dateStamp, sizeof(dateStamp), "%Y%m%d", &tm_utc);

    std::string authHeader = buildSigV4AuthHeader(
        "PUT", canonicalUri, host, payloadHash, amzDate, dateStamp);
    if (authHeader.empty()) {
        ESP_LOGE(TAG, "Failed to compute AWS SigV4 signature");
        return false;
    }

    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = HTTP_METHOD_PUT;
    cfg.timeout_ms = 30000;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;

    const char* contentType = (filePath.size() > 5 &&
                               filePath.compare(filePath.size() - 5, 5, ".json") == 0)
                                  ? "application/json"
                                  : "image/jpeg";
    esp_http_client_set_header(client, "Content-Type", contentType);
    esp_http_client_set_header(client, "x-amz-date", amzDate);
    esp_http_client_set_header(client, "x-amz-content-sha256", payloadHash.c_str());
    esp_http_client_set_header(client, "Authorization", authHeader.c_str());

    bool ok = false;
    FILE* f = fopen(full.c_str(), "rb");
    if (f) {
        if (esp_http_client_open(client, static_cast<int>(fileSize)) == ESP_OK) {
            uint8_t buf[4096];
            size_t n = 0;
            bool write_ok = true;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
                int w = esp_http_client_write(client, reinterpret_cast<const char*>(buf), static_cast<int>(n));
                if (w != static_cast<int>(n)) {
                    write_ok = false;
                    break;
                }
            }
            if (write_ok) {
                esp_http_client_fetch_headers(client);
                int status = esp_http_client_get_status_code(client);
                ok = (status == 200 || status == 201);
                if (!ok) {
                    ESP_LOGE(TAG, "S3 PUT %s returned HTTP %d", s3Key.c_str(), status);
                }
            }
            esp_http_client_close(client);
        }
        fclose(f);
    }

    esp_http_client_cleanup(client);
    return ok;
}

uint32_t UploadManager::getPendingCount() {
    auto allDirs = StorageManager::getCaptureDirectories();
    uint32_t pending = 0;
    for (const auto& d : allDirs) {
        if (!isDirectoryUploaded(d)) pending++;
    }
    return pending;
}

void UploadManager::printStatistics() {
    ESP_LOGI(TAG, "Upload stats: uploaded=%lu failed=%lu tracked=%lu pending=%lu",
             (unsigned long)totalUploaded, (unsigned long)totalFailed,
             (unsigned long)uploadedDirectories.size(), (unsigned long)getPendingCount());
}
