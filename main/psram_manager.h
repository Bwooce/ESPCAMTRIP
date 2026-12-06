#ifndef PSRAM_MANAGER_H
#define PSRAM_MANAGER_H

#include <stddef.h>
#include <stdint.h>

class PSRAMManager {
public:
    static bool init();
    static bool isAvailable() { return psram_available; }

    static size_t getTotalSize() { return psram_size; }
    static size_t getFreeSize();
    static size_t getUsedSize();
    static float getUsagePercent();

    static void* allocate(size_t size, bool force_psram = false);
    static void* reallocate(void* ptr, size_t size);
    static void deallocate(void* ptr);

    static void* allocateCameraBuffer(size_t size);
    static void* allocateImageBuffer(size_t width, size_t height, size_t bytes_per_pixel = 1);

    static void printMemoryStatus();
    static void printDetailedStatus();
    static bool checkMemoryHealth();
    static bool hasLowMemory();

private:
    static bool psram_available;
    static size_t psram_size;
};

#define PSRAM_MALLOC(size) PSRAMManager::allocate(size, true)
#define PSRAM_FREE(ptr) PSRAMManager::deallocate(ptr)
#define CAMERA_BUFFER_MALLOC(size) PSRAMManager::allocateCameraBuffer(size)

#endif // PSRAM_MANAGER_H
