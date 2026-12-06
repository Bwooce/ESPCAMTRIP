#ifndef STORAGE_MANAGER_H
#define STORAGE_MANAGER_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <time.h>
#include <string>
#include <vector>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdmmc_cmd.h"

class StorageManager {
public:
    static bool init();
    static void deinit();
    static bool isMounted() { return initialized; }
    static bool verifyCard();

    // Thread-safe atomic file operations (preferred)
    static bool writeFileAtomic(const std::string& path, const uint8_t* data, size_t size);
    static bool readFileAtomic(const std::string& path, std::vector<uint8_t>& data);
    static bool exists(const std::string& path);
    static bool remove(const std::string& path);
    static bool mkdir(const std::string& path);
    static bool rmdir(const std::string& path);

    // Full VFS path helper ("/foo" -> "/sdcard/foo")
    static std::string fullPath(const std::string& path);

    // Directory operations
    static std::vector<std::string> listDirectory(const std::string& path);
    static std::vector<std::string> getCaptureDirectories();
    static bool removeDirectoryRecursively(const std::string& path);

    // Space management
    static void getSpaceInfo(uint64_t& totalBytes, uint64_t& usedBytes);
    static bool ensureMinimumSpace();
    static void performCleanup();

    // Utility
    static time_t extractTimestampFromDirectory(const std::string& directory);
    static bool writeLogEntry(const std::string& filename, const std::string& entry);

private:
    static SemaphoreHandle_t sdMutex;
    static sdmmc_card_t* card;
    static bool initialized;

    static void cleanupOldDirectories();
    static bool takeMutex(uint32_t timeoutMs = portMAX_DELAY);
    static void giveMutex();
};

#endif // STORAGE_MANAGER_H
