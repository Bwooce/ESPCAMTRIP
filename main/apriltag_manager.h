#ifndef APRILTAG_MANAGER_H
#define APRILTAG_MANAGER_H

#include <stdint.h>
#include <stdbool.h>
#include "esp_camera.h"

struct apriltag_detector;
struct apriltag_family;
struct apriltag_detection;

struct AprilTagDetection {
    int id;
    float center_x;
    float center_y;
    float corners[8];

    bool pose_valid;
    float translation[3];
    float rotation[3][3];

    float decision_margin;
    float tag_size_pixels;
};

struct AprilTagStatistics {
    uint32_t frames_processed;
    uint32_t total_detections;
    uint32_t pose_estimates;
    uint32_t avg_process_time_ms;
    uint32_t max_process_time_ms;
    uint64_t total_process_time;
    uint32_t detection_failures;

    void reset() {
        frames_processed = 0;
        total_detections = 0;
        pose_estimates = 0;
        avg_process_time_ms = 0;
        max_process_time_ms = 0;
        total_process_time = 0;
        detection_failures = 0;
    }
};

class AprilTagManager {
public:
    static bool init();
    static void deinit();
    static bool isInitialized() { return initialized; }
    static void setEnabled(bool enable) { enabled = enable; }
    static bool isEnabled() { return enabled; }

    static int processFrame(camera_fb_t* frame_buffer);
    static int processFrameData(uint8_t* frame_data, int width, int height);

    static AprilTagDetection getLastDetection() { return last_detection; }
    static bool hasActiveDetection();
    static uint32_t getDetectionAge();

    static void setTagSize(float size_meters) { tag_size_m = size_meters; }
    static void setCameraIntrinsics(float fx, float fy, float cx, float cy);

    static AprilTagStatistics getStatistics() { return stats; }
    static void resetStatistics() { stats.reset(); }
    static void printStatistics();

    static bool isPoseEstimationReady();
    static bool convertToMAVLinkTarget(const AprilTagDetection& detection,
                                       float* angle_x, float* angle_y, float* distance);

private:
    static bool initialized;
    static bool enabled;
    static apriltag_detector* detector;
    static apriltag_family* tag_family;
    static float tag_size_m;
    static float camera_fx;
    static float camera_fy;
    static float camera_cx;
    static float camera_cy;
    static uint32_t last_detection_time;
    static AprilTagDetection last_detection;
    static bool has_active_detection;
    static AprilTagStatistics stats;

    static bool initializeDetector();
    static void deinitializeDetector();
    static bool estimatePose(apriltag_detection* detection, AprilTagDetection* result);
    static void updateStatistics(uint32_t process_time_ms, int detection_count);
};

#endif // APRILTAG_MANAGER_H
