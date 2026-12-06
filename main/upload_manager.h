#ifndef UPLOAD_MANAGER_H
#define UPLOAD_MANAGER_H

#include <stdint.h>
#include <stddef.h>
#include <string>
#include <vector>

class UploadManager {
public:
    static void loadTracking();
    static void saveTracking();
    static bool isDirectoryUploaded(const std::string& directory);
    static void markDirectoryAsUploaded(const std::string& directory);
    static void removeFromTracking(const std::string& directory);

    static void uploadPendingDirectories();
    static bool uploadDirectory(const std::string& directoryPath);
    static bool uploadFile(const std::string& filePath, const std::string& directoryPath);

    static uint32_t getUploadedCount() { return static_cast<uint32_t>(uploadedDirectories.size()); }
    static uint32_t getPendingCount();
    static void printStatistics();

private:
    static std::vector<std::string> uploadedDirectories;
    static uint32_t totalUploaded;
    static uint32_t totalFailed;

    static std::string extractName(const std::string& path);
    static bool computeFileSha256Hex(const std::string& fullPath, std::string& outHex, size_t& outSize);
    static bool sha256Hex(const uint8_t* data, size_t len, std::string& outHex);
    static bool hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* msg, size_t msgLen, uint8_t out[32]);
    static std::string toHexLower(const uint8_t* data, size_t len);
    static std::string buildSigV4AuthHeader(
        const std::string& method,
        const std::string& canonicalUri,
        const std::string& host,
        const std::string& payloadHashHex,
        const std::string& amzDate,
        const std::string& dateStamp
    );
};

#endif // UPLOAD_MANAGER_H
