#include "storage_manager.h"
#include "config.h"

#include <algorithm>
#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "sdkconfig.h"

#if CONFIG_ESPCAMTRIP_SD_MODE_SDSPI
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#else
#include "driver/sdmmc_host.h"
#endif

static const char* TAG = "storage";

SemaphoreHandle_t StorageManager::sdMutex = nullptr;
sdmmc_card_t* StorageManager::card = nullptr;
bool StorageManager::initialized = false;

std::string StorageManager::fullPath(const std::string& path) {
    const std::string mp = Config::storage.MOUNT_POINT;
    if (path.rfind(mp, 0) == 0) {
        return path;
    }
    if (!path.empty() && path[0] == '/') {
        return mp + path;
    }
    return mp + "/" + path;
}

bool StorageManager::takeMutex(uint32_t timeoutMs) {
    if (!sdMutex) return false;
    TickType_t ticks = (timeoutMs == portMAX_DELAY) ? portMAX_DELAY : pdMS_TO_TICKS(timeoutMs);
    return xSemaphoreTake(sdMutex, ticks) == pdTRUE;
}

void StorageManager::giveMutex() {
    if (sdMutex) xSemaphoreGive(sdMutex);
}

bool StorageManager::init() {
    ESP_LOGI(TAG, "Initializing storage manager...");

    if (!sdMutex) {
        sdMutex = xSemaphoreCreateMutex();
        if (!sdMutex) {
            ESP_LOGE(TAG, "Failed to create SD mutex");
            return false;
        }
    }

    if (!takeMutex()) return false;

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {};
    mount_config.format_if_mount_failed = false;
    mount_config.max_files = 8;
    mount_config.allocation_unit_size = 16 * 1024;

    esp_err_t ret = ESP_FAIL;

#if CONFIG_ESPCAMTRIP_SD_MODE_SDSPI
    ESP_LOGI(TAG, "Mounting microSD via SDSPI (MOSI=%d MISO=%d CLK=%d CS=%d)",
             CONFIG_ESPCAMTRIP_SD_SPI_MOSI, CONFIG_ESPCAMTRIP_SD_SPI_MISO,
             CONFIG_ESPCAMTRIP_SD_SPI_CLK, CONFIG_ESPCAMTRIP_SD_SPI_CS);

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    spi_bus_config_t bus_cfg = {};
    bus_cfg.mosi_io_num = CONFIG_ESPCAMTRIP_SD_SPI_MOSI;
    bus_cfg.miso_io_num = CONFIG_ESPCAMTRIP_SD_SPI_MISO;
    bus_cfg.sclk_io_num = CONFIG_ESPCAMTRIP_SD_SPI_CLK;
    bus_cfg.quadwp_io_num = -1;
    bus_cfg.quadhd_io_num = -1;
    bus_cfg.max_transfer_sz = 4000;

    ret = spi_bus_initialize(static_cast<spi_host_device_t>(host.slot), &bus_cfg, SDSPI_DEFAULT_DMA);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(ret));
        giveMutex();
        return false;
    }

    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = static_cast<gpio_num_t>(CONFIG_ESPCAMTRIP_SD_SPI_CS);
    slot_config.host_id = static_cast<spi_host_device_t>(host.slot);

    ret = esp_vfs_fat_sdspi_mount(Config::storage.MOUNT_POINT, &host, &slot_config, &mount_config, &card);
#else
    ESP_LOGI(TAG, "Mounting microSD via SD_MMC (1-bit)");
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.width = 1;
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    ret = esp_vfs_fat_sdmmc_mount(Config::storage.MOUNT_POINT, &host, &slot_config, &mount_config, &card);
#endif

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SD card mount failed: %s", esp_err_to_name(ret));
        giveMutex();
        return false;
    }

    initialized = true;
    giveMutex();

    uint64_t total = 0, used = 0;
    getSpaceInfo(total, used);
    ESP_LOGI(TAG, "SD card mounted: %.2f / %.2f GB used",
             used / (1024.0 * 1024.0 * 1024.0),
             total / (1024.0 * 1024.0 * 1024.0));

    if (!verifyCard()) {
        ESP_LOGW(TAG, "SD card write/read verification failed");
        return false;
    }

    return true;
}

void StorageManager::deinit() {
    if (!initialized) return;
    if (takeMutex()) {
        esp_vfs_fat_sdcard_unmount(Config::storage.MOUNT_POINT, card);
        card = nullptr;
        initialized = false;
        giveMutex();
    }
}

bool StorageManager::verifyCard() {
    if (!initialized) return false;
    const std::string testFile = "/test_write.tmp";
    const char* payload = "ESPCAMTRIP SD test";
    if (!writeFileAtomic(testFile, reinterpret_cast<const uint8_t*>(payload), strlen(payload))) {
        return false;
    }
    std::vector<uint8_t> readBack;
    bool ok = readFileAtomic(testFile, readBack) &&
              readBack.size() == strlen(payload) &&
              memcmp(readBack.data(), payload, strlen(payload)) == 0;
    remove(testFile);
    return ok;
}

bool StorageManager::writeFileAtomic(const std::string& path, const uint8_t* data, size_t size) {
    if (!initialized || (!data && size > 0)) return false;
    if (!takeMutex()) return false;

    std::string fp = fullPath(path);
    FILE* f = fopen(fp.c_str(), "wb");
    bool ok = false;
    if (f) {
        size_t written = (size > 0) ? fwrite(data, 1, size, f) : 0;
        fflush(f);
        fclose(f);
        ok = (written == size);
    } else {
        ESP_LOGE(TAG, "fopen(%s, wb) failed: errno=%d", fp.c_str(), errno);
    }

    giveMutex();
    return ok;
}

bool StorageManager::readFileAtomic(const std::string& path, std::vector<uint8_t>& data) {
    if (!initialized) return false;
    if (!takeMutex()) return false;

    std::string fp = fullPath(path);
    FILE* f = fopen(fp.c_str(), "rb");
    bool ok = false;
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz >= 0) {
            data.resize(static_cast<size_t>(sz));
            size_t n = (sz > 0) ? fread(data.data(), 1, static_cast<size_t>(sz), f) : 0;
            ok = (n == static_cast<size_t>(sz));
        }
        fclose(f);
    }

    giveMutex();
    return ok;
}

bool StorageManager::exists(const std::string& path) {
    if (!initialized) return false;
    if (!takeMutex()) return false;
    struct stat st;
    bool res = (stat(fullPath(path).c_str(), &st) == 0);
    giveMutex();
    return res;
}

bool StorageManager::remove(const std::string& path) {
    if (!initialized) return false;
    if (!takeMutex()) return false;
    bool res = (unlink(fullPath(path).c_str()) == 0);
    giveMutex();
    return res;
}

bool StorageManager::mkdir(const std::string& path) {
    if (!initialized) return false;
    if (!takeMutex()) return false;
    std::string fp = fullPath(path);
    int r = ::mkdir(fp.c_str(), 0755);
    bool res = (r == 0 || errno == EEXIST);
    giveMutex();
    return res;
}

bool StorageManager::rmdir(const std::string& path) {
    if (!initialized) return false;
    if (!takeMutex()) return false;
    bool res = (::rmdir(fullPath(path).c_str()) == 0);
    giveMutex();
    return res;
}

std::vector<std::string> StorageManager::listDirectory(const std::string& path) {
    std::vector<std::string> entries;
    if (!initialized) return entries;
    if (!takeMutex()) return entries;

    std::string fp = fullPath(path);
    DIR* dir = opendir(fp.c_str());
    if (dir) {
        struct dirent* ent;
        while ((ent = readdir(dir)) != nullptr) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            std::string rel = path;
            if (!rel.empty() && rel.back() != '/') rel += '/';
            rel += ent->d_name;
            entries.push_back(rel);
        }
        closedir(dir);
    }

    giveMutex();
    return entries;
}

std::vector<std::string> StorageManager::getCaptureDirectories() {
    std::vector<std::string> dirs;
    if (!initialized) return dirs;
    if (!takeMutex()) return dirs;

    DIR* dir = opendir(Config::storage.MOUNT_POINT);
    if (dir) {
        struct dirent* ent;
        while ((ent = readdir(dir)) != nullptr) {
            if (strncmp(ent->d_name, "capture_", 8) == 0) {
                std::string full = std::string(Config::storage.MOUNT_POINT) + "/" + ent->d_name;
                struct stat st;
                if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                    dirs.push_back(std::string("/") + ent->d_name);
                }
            }
        }
        closedir(dir);
    }

    giveMutex();
    std::sort(dirs.begin(), dirs.end());
    return dirs;
}

bool StorageManager::removeDirectoryRecursively(const std::string& path) {
    if (!initialized) return false;
    std::vector<std::string> files = listDirectory(path);
    bool ok = true;
    for (const auto& f : files) {
        struct stat st;
        if (stat(fullPath(f).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            ok &= removeDirectoryRecursively(f);
        } else {
            ok &= remove(f);
        }
    }
    return ok && rmdir(path);
}

void StorageManager::getSpaceInfo(uint64_t& totalBytes, uint64_t& usedBytes) {
    totalBytes = 0;
    usedBytes = 0;
    if (!initialized) return;
    if (!takeMutex()) return;

    FATFS* fs = nullptr;
    DWORD freeClusters = 0;
    if (f_getfree("0:", &freeClusters, &fs) == FR_OK && fs) {
        uint64_t totalSectors = static_cast<uint64_t>(fs->n_fatent - 2) * fs->csize;
        uint64_t freeSectors = static_cast<uint64_t>(freeClusters) * fs->csize;
        totalBytes = totalSectors * 512ULL;
        uint64_t freeBytes = freeSectors * 512ULL;
        usedBytes = (totalBytes > freeBytes) ? (totalBytes - freeBytes) : 0;
    }

    giveMutex();
}

bool StorageManager::ensureMinimumSpace() {
    if (!initialized) return false;
    uint64_t total = 0, used = 0;
    getSpaceInfo(total, used);
    uint64_t freeMb = (total > used) ? ((total - used) / (1024ULL * 1024ULL)) : 0;
    if (freeMb >= Config::storage.MIN_FREE_SPACE_MB) {
        return true;
    }
    ESP_LOGW(TAG, "Low SD space (%llu MB free < %lu MB), running cleanup",
             (unsigned long long)freeMb, (unsigned long)Config::storage.MIN_FREE_SPACE_MB);
    performCleanup();
    getSpaceInfo(total, used);
    freeMb = (total > used) ? ((total - used) / (1024ULL * 1024ULL)) : 0;
    return freeMb >= Config::storage.MIN_FREE_SPACE_MB;
}

void StorageManager::performCleanup() {
    if (!initialized) return;
    cleanupOldDirectories();
}

time_t StorageManager::extractTimestampFromDirectory(const std::string& directory) {
    size_t pos = directory.find("capture_");
    if (pos == std::string::npos) return 0;
    const char* ts = directory.c_str() + pos + 8;
    struct tm tm_val = {};
    if (sscanf(ts, "%4d%2d%2d_%2d%2d%2d",
               &tm_val.tm_year, &tm_val.tm_mon, &tm_val.tm_mday,
               &tm_val.tm_hour, &tm_val.tm_min, &tm_val.tm_sec) == 6) {
        tm_val.tm_year -= 1900;
        tm_val.tm_mon -= 1;
        return mktime(&tm_val);
    }
    return 0;
}

void StorageManager::cleanupOldDirectories() {
    time_t now = time(nullptr);
    if (now < 1700000000) {
        return; // Clock not synced yet; do not delete directories
    }
    time_t cutoff = now - static_cast<time_t>(Config::storage.DIRECTORY_RETENTION_DAYS) * 86400;
    auto dirs = getCaptureDirectories();
    for (const auto& d : dirs) {
        time_t ts = extractTimestampFromDirectory(d);
        if (ts > 0 && ts < cutoff) {
            ESP_LOGI(TAG, "Removing expired capture directory %s", d.c_str());
            removeDirectoryRecursively(d);
        }
    }
}

bool StorageManager::writeLogEntry(const std::string& filename, const std::string& entry) {
    if (!initialized) return false;
    if (!takeMutex()) return false;
    FILE* f = fopen(fullPath(filename).c_str(), "ab");
    bool ok = false;
    if (f) {
        fprintf(f, "%s\n", entry.c_str());
        fclose(f);
        ok = true;
    }
    giveMutex();
    return ok;
}
