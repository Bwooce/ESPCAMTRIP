#include "psram_manager.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_log.h"
#include <string.h>

static const char* TAG = "psram";

bool PSRAMManager::psram_available = false;
size_t PSRAMManager::psram_size = 0;

bool PSRAMManager::init() {
    if (!esp_psram_is_initialized()) {
        ESP_LOGW(TAG, "PSRAM is not initialized");
        psram_available = false;
        psram_size = 0;
        return false;
    }

    psram_size = esp_psram_get_size();
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (psram_size == 0 || free_psram == 0) {
        ESP_LOGW(TAG, "PSRAM detected with 0 usable bytes");
        psram_available = false;
        return false;
    }

    void* test = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
    if (!test) {
        ESP_LOGE(TAG, "PSRAM allocation test failed");
        psram_available = false;
        return false;
    }
    memset(test, 0xA5, 1024);
    heap_caps_free(test);

    psram_available = true;
    ESP_LOGI(TAG, "PSRAM ready: %.2f MB total, %.2f MB free",
             psram_size / (1024.0 * 1024.0),
             free_psram / (1024.0 * 1024.0));
    return true;
}

size_t PSRAMManager::getFreeSize() {
    return psram_available ? heap_caps_get_free_size(MALLOC_CAP_SPIRAM) : 0;
}

size_t PSRAMManager::getUsedSize() {
    size_t free_sz = getFreeSize();
    return (psram_size > free_sz) ? (psram_size - free_sz) : 0;
}

float PSRAMManager::getUsagePercent() {
    if (psram_size == 0) return 0.0f;
    return (100.0f * static_cast<float>(getUsedSize())) / static_cast<float>(psram_size);
}

void* PSRAMManager::allocate(size_t size, bool force_psram) {
    if (size == 0) return nullptr;
    if (psram_available && (force_psram || size > 1024)) {
        void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p) return p;
    }
    return heap_caps_malloc(size, MALLOC_CAP_8BIT);
}

void* PSRAMManager::reallocate(void* ptr, size_t size) {
    if (psram_available && size > 1024) {
        void* p = heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p) return p;
    }
    return heap_caps_realloc(ptr, size, MALLOC_CAP_8BIT);
}

void PSRAMManager::deallocate(void* ptr) {
    if (ptr) heap_caps_free(ptr);
}

void* PSRAMManager::allocateCameraBuffer(size_t size) {
    return allocate(size, true);
}

void* PSRAMManager::allocateImageBuffer(size_t width, size_t height, size_t bytes_per_pixel) {
    return allocate(width * height * bytes_per_pixel, true);
}

void PSRAMManager::printMemoryStatus() {
    ESP_LOGI(TAG, "Heap internal free: %u B | PSRAM free: %u / %u B (%.1f%% used)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)getFreeSize(),
             (unsigned)psram_size,
             getUsagePercent());
}

void PSRAMManager::printDetailedStatus() {
    printMemoryStatus();
    ESP_LOGI(TAG, "Largest free blocks: internal=%u B, psram=%u B",
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

bool PSRAMManager::checkMemoryHealth() {
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > 32768 &&
           (!psram_available || getFreeSize() > 512 * 1024);
}

bool PSRAMManager::hasLowMemory() {
    return !checkMemoryHealth();
}
