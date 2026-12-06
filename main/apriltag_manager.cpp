#include "apriltag_manager.h"
#include "app_time.h"
#include "config.h"

#include <math.h>
#include <string.h>
#include "esp_log.h"
#include "sdkconfig.h"

#if CONFIG_ESPCAMTRIP_APRILTAG_ENABLED
#pragma push_macro("IRAM_ATTR")
#undef IRAM_ATTR
extern "C" {
#include "apriltag.h"
#include "tag36h11.h"
#include "apriltag_pose.h"
}
#pragma pop_macro("IRAM_ATTR")
#endif

static const char* TAG = "apriltag_mgr";

bool AprilTagManager::initialized = false;
bool AprilTagManager::enabled = false;
apriltag_detector* AprilTagManager::detector = nullptr;
apriltag_family* AprilTagManager::tag_family = nullptr;
float AprilTagManager::tag_size_m = 0.165f;
float AprilTagManager::camera_fx = 500.0f;
float AprilTagManager::camera_fy = 500.0f;
float AprilTagManager::camera_cx = 320.0f;
float AprilTagManager::camera_cy = 240.0f;
uint32_t AprilTagManager::last_detection_time = 0;
AprilTagDetection AprilTagManager::last_detection = {};
bool AprilTagManager::has_active_detection = false;
AprilTagStatistics AprilTagManager::stats = {};

bool AprilTagManager::init() {
#if CONFIG_ESPCAMTRIP_APRILTAG_ENABLED
    if (initialized) return true;
    if (!Config::apriltag.enabled) {
        ESP_LOGI(TAG, "AprilTag disabled in configuration");
        return false;
    }

    tag_size_m = Config::apriltag.tag_size_m;
    camera_fx = Config::apriltag.focal_length_px;
    camera_fy = Config::apriltag.focal_length_px;
    camera_cx = Config::apriltag.cx;
    camera_cy = Config::apriltag.cy;

    if (!initializeDetector()) {
        return false;
    }

    stats.reset();
    last_detection_time = 0;
    has_active_detection = false;
    initialized = true;
    enabled = true;
    ESP_LOGI(TAG, "AprilTag initialized (tag36h11, size=%.3f m, fx=%.1f)",
             tag_size_m, camera_fx);
    return true;
#else
    ESP_LOGI(TAG, "AprilTag disabled at compile time (CONFIG_ESPCAMTRIP_APRILTAG_ENABLED=n)");
    return false;
#endif
}

void AprilTagManager::deinit() {
    if (!initialized) return;
#if CONFIG_ESPCAMTRIP_APRILTAG_ENABLED
    deinitializeDetector();
#endif
    initialized = false;
    enabled = false;
    has_active_detection = false;
}

bool AprilTagManager::initializeDetector() {
#if CONFIG_ESPCAMTRIP_APRILTAG_ENABLED
    detector = apriltag_detector_create();
    if (!detector) {
        ESP_LOGE(TAG, "apriltag_detector_create failed");
        return false;
    }

    detector->quad_decimate = Config::apriltag.quad_decimate;
    detector->quad_sigma = 0.0f;
    detector->nthreads = 1;
    detector->refine_edges = 1;
    detector->decode_sharpening = 0.25f;

    tag_family = tag36h11_create();
    if (!tag_family) {
        apriltag_detector_destroy(detector);
        detector = nullptr;
        ESP_LOGE(TAG, "tag36h11_create failed");
        return false;
    }

    apriltag_detector_add_family(detector, tag_family);
    return true;
#else
    return false;
#endif
}

void AprilTagManager::deinitializeDetector() {
#if CONFIG_ESPCAMTRIP_APRILTAG_ENABLED
    if (detector && tag_family) {
        apriltag_detector_remove_family(detector, tag_family);
    }
    if (tag_family) {
        tag36h11_destroy(tag_family);
        tag_family = nullptr;
    }
    if (detector) {
        apriltag_detector_destroy(detector);
        detector = nullptr;
    }
#endif
}

int AprilTagManager::processFrame(camera_fb_t* frame_buffer) {
    if (!frame_buffer || !frame_buffer->buf) return 0;
    if (frame_buffer->format != PIXFORMAT_GRAYSCALE) {
        ESP_LOGW(TAG, "Expected GRAYSCALE frame for AprilTag, got format=%d", frame_buffer->format);
        return 0;
    }
    return processFrameData(frame_buffer->buf, frame_buffer->width, frame_buffer->height);
}

int AprilTagManager::processFrameData(uint8_t* frame_data, int width, int height) {
#if CONFIG_ESPCAMTRIP_APRILTAG_ENABLED
    if (!initialized || !enabled || !detector || !frame_data || width <= 0 || height <= 0) {
        return 0;
    }

    uint32_t start = app_millis();
    image_u8_t im = {
        .width = width,
        .height = height,
        .stride = width,
        .buf = frame_data
    };

    zarray_t* detections = apriltag_detector_detect(detector, &im);
    int num = zarray_size(detections);
    int best_idx = -1;
    float best_margin = Config::apriltag.decision_margin;

    for (int i = 0; i < num; i++) {
        apriltag_detection_t* det = nullptr;
        zarray_get(detections, i, &det);
        if (det && det->decision_margin >= best_margin) {
            best_margin = det->decision_margin;
            best_idx = i;
        }
    }

    int accepted = 0;
    if (best_idx >= 0) {
        apriltag_detection_t* det = nullptr;
        zarray_get(detections, best_idx, &det);
        if (det) {
            AprilTagDetection res = {};
            res.id = det->id;
            res.center_x = static_cast<float>(det->c[0]);
            res.center_y = static_cast<float>(det->c[1]);
            res.decision_margin = det->decision_margin;
            for (int c = 0; c < 4; c++) {
                res.corners[c * 2] = static_cast<float>(det->p[c][0]);
                res.corners[c * 2 + 1] = static_cast<float>(det->p[c][1]);
            }
            float dx = res.corners[2] - res.corners[0];
            float dy = res.corners[3] - res.corners[1];
            res.tag_size_pixels = sqrtf(dx * dx + dy * dy);
            res.pose_valid = estimatePose(det, &res);

            last_detection = res;
            last_detection_time = app_millis();
            has_active_detection = true;
            accepted = 1;
        }
    }

    apriltag_detections_destroy(detections);
    updateStatistics(app_millis() - start, accepted);
    return accepted;
#else
    (void)frame_data;
    (void)width;
    (void)height;
    return 0;
#endif
}

bool AprilTagManager::estimatePose(apriltag_detection* detection, AprilTagDetection* result) {
#if CONFIG_ESPCAMTRIP_APRILTAG_ENABLED
    if (!detection || !result || !isPoseEstimationReady()) return false;

    apriltag_detection_info_t info = {};
    info.det = detection;
    info.tagsize = tag_size_m;
    info.fx = camera_fx;
    info.fy = camera_fy;
    info.cx = camera_cx;
    info.cy = camera_cy;

    apriltag_pose_t pose = {};
    estimate_tag_pose(&info, &pose);

    bool ok = false;
    if (pose.t && pose.R) {
        result->translation[0] = static_cast<float>(pose.t->data[0]);
        result->translation[1] = static_cast<float>(pose.t->data[1]);
        result->translation[2] = static_cast<float>(pose.t->data[2]);
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                result->rotation[r][c] = static_cast<float>(pose.R->data[r * 3 + c]);
            }
        }
        stats.pose_estimates++;
        ok = true;
    }

    if (pose.t) matd_destroy(pose.t);
    if (pose.R) matd_destroy(pose.R);
    return ok;
#else
    (void)detection;
    (void)result;
    return false;
#endif
}

void AprilTagManager::updateStatistics(uint32_t process_time_ms, int detection_count) {
    stats.frames_processed++;
    stats.total_detections += static_cast<uint32_t>(detection_count);
    stats.total_process_time += process_time_ms;
    stats.avg_process_time_ms = static_cast<uint32_t>(stats.total_process_time / stats.frames_processed);
    if (process_time_ms > stats.max_process_time_ms) {
        stats.max_process_time_ms = process_time_ms;
    }
}

bool AprilTagManager::hasActiveDetection() {
    return has_active_detection && (app_millis() - last_detection_time < 1000);
}

uint32_t AprilTagManager::getDetectionAge() {
    if (!has_active_detection) return UINT32_MAX;
    return app_millis() - last_detection_time;
}

void AprilTagManager::setCameraIntrinsics(float fx, float fy, float cx, float cy) {
    camera_fx = fx;
    camera_fy = fy;
    camera_cx = cx;
    camera_cy = cy;
}

bool AprilTagManager::isPoseEstimationReady() {
    return tag_size_m > 0.0f && camera_fx > 0.0f && camera_fy > 0.0f;
}

bool AprilTagManager::convertToMAVLinkTarget(const AprilTagDetection& detection,
                                             float* angle_x, float* angle_y, float* distance) {
    if (!angle_x || !angle_y || !distance) return false;
    if (camera_fx <= 0.0f || camera_fy <= 0.0f) return false;

    *angle_x = atan2f(detection.center_x - camera_cx, camera_fx);
    *angle_y = atan2f(detection.center_y - camera_cy, camera_fy);

    if (detection.pose_valid && detection.translation[2] > 0.0f) {
        float x = detection.translation[0];
        float y = detection.translation[1];
        float z = detection.translation[2];
        *distance = sqrtf(x * x + y * y + z * z);
    } else if (detection.tag_size_pixels > 1.0f) {
        *distance = (tag_size_m * camera_fx) / detection.tag_size_pixels;
    } else {
        *distance = 0.0f;
    }
    return true;
}

void AprilTagManager::printStatistics() {
    ESP_LOGI(TAG, "AprilTag stats: frames=%lu detections=%lu poses=%lu avg=%lu ms max=%lu ms",
             (unsigned long)stats.frames_processed,
             (unsigned long)stats.total_detections,
             (unsigned long)stats.pose_estimates,
             (unsigned long)stats.avg_process_time_ms,
             (unsigned long)stats.max_process_time_ms);
}
