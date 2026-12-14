/*
 * MIT License
 *
 * Copyright (c) 2025 Analog Devices, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <ADIController.h>
#include <aditof/log.h>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <unordered_map>

#define ADI_CONTROLLER_MAX_FRAME_QUEUE_SIZE 8

using namespace adicontroller;

ADIController::ADIController(
    std::vector<std::shared_ptr<aditof::Camera>> camerasList)
    : m_cameraInUse(-1), m_frameRequested(false), m_stopFlag(true) {

    m_prev_frame_number = -1;
    m_current_frame_number = 0;
    m_cameras = camerasList;
    if (m_cameras.size()) {
        // Use the first camera that is found
        m_cameraInUse = 0;
        auto camera = m_cameras[static_cast<unsigned int>(m_cameraInUse)];
        m_framePtr = std::make_shared<aditof::Frame>();
    } else {
        LOG(WARNING) << "No cameras found!";
    }
}

ADIController::~ADIController() {
    if (m_cameraInUse == -1) {
        return;
    }
    // Avoid redundant camera->stop() calls (e.g. ADIView already called
    // StopCapture()); repeating them is harmless but noisy for offline
    // playback, which logs an error when the file stream is already closed.
    if (!m_stopFlag) {
        StopCapture();
    }
}

void ADIController::StartCapture(const uint32_t frameRate) {
    if (m_cameraInUse == -1) {
        return;
    }

    setDropOldestWhenQueueFull(
        true); // Default to dropping oldest frames when queue is full
    m_fps_startTime = std::chrono::system_clock::now();
    m_last_frame_time = std::chrono::steady_clock::time_point();
    m_fps_ema_initialized = false;
    m_fps_ema = static_cast<float>(frameRate); // seed EMA at configured rate
    m_framerate = m_fps_ema;                   // show correct rate immediately
    m_frame_counter = 0;
    m_stopFlag = false;
    m_frames_lost = 0;
    m_prev_frame_number = static_cast<uint32_t>(-1);
    m_current_frame_number = 0;
    m_frame_history.clear();
    m_workerThread = std::thread([this]() { captureFrames(); });
}

void ADIController::StopCapture() {
    if (m_cameraInUse == -1) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_requestMutex);
        m_stopFlag = true;
    }
    m_requestCv.notify_one();
    // Join before camera->stop() so the worker never requests a frame from a
    // stopped camera.
    if (m_workerThread.joinable()) {
        m_workerThread.join();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    m_cameras[m_cameraInUse]->stop();
    m_queue.erase();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
}

void ADIController::setMode(const uint8_t &mode) {
    if (m_cameraInUse == -1) {
        return;
    }
    auto camera = m_cameras[static_cast<unsigned int>(m_cameraInUse)];
    camera->setMode(mode);
}

std::shared_ptr<aditof::Frame> ADIController::getFrame() {
    return m_queue.empty() ? nullptr : m_queue.dequeue();
}

bool ADIController::requestFrame() {
    std::unique_lock<std::mutex> lock(m_requestMutex, std::try_to_lock);

    if (!lock.owns_lock()) {
        return false;
    }

    m_frameRequested = true;
    lock.unlock();
    m_requestCv.notify_one();
    return true;
}

bool ADIController::hasCamera() const { return !m_cameras.empty(); }

void ADIController::setDropOldestWhenQueueFull(bool enable) {
    m_dropOldestWhenQueueFull.store(enable, std::memory_order_relaxed);
    LOG(INFO) << "Queue overflow policy updated: dropOldestWhenQueueFull="
              << (enable ? "true" : "false")
              << ", maxQueueSize=" << ADI_CONTROLLER_MAX_FRAME_QUEUE_SIZE;
}

bool ADIController::getDropOldestWhenQueueFull() const {
    return m_dropOldestWhenQueueFull.load(std::memory_order_relaxed);
}

void ADIController::calculateFrameLoss(const uint32_t frameNumber,
                                       uint32_t &prevFrameNumber,
                                       uint32_t &currentFrameNumber) {

    // Do frame loss calculation.
    prevFrameNumber = currentFrameNumber;
    currentFrameNumber = frameNumber;

    if (currentFrameNumber <= prevFrameNumber) {
        // Frame counter wrapped or was reset – not real frame loss
        return;
    }

    // In mode fusion the frameNumber advances by m_frame_number_step (2) per
    // delivered frame, so only count gaps beyond that step as real loss.
    const uint32_t delta = currentFrameNumber - prevFrameNumber;
    const uint32_t step = m_frame_number_step ? m_frame_number_step : 1;
    if (delta > step) {
        m_frames_lost += (delta / step) - 1;
    }
}

void ADIController::enqueueFrameWithOverflowPolicy(
    const std::shared_ptr<aditof::Frame> &frame) {
    if (m_dropOldestWhenQueueFull.load(std::memory_order_relaxed) &&
        m_queue.size() >= ADI_CONTROLLER_MAX_FRAME_QUEUE_SIZE) {
        // Viewer can't keep up: throttle the display rate by 5% so
        // shouldDropFrame() skips more frames. Clamp to 2 so m_preview_rate
        // never reaches 1, which would switch captureFrames() into
        // request-driven mode and stall the SDK pipeline.
        uint32_t throttled = (m_preview_rate * 95) / 100;
        m_preview_rate = std::max(throttled, 2u);
        LOG(INFO) << "Viewer behind, display rate throttled to "
                  << m_preview_rate << " FPS";
        std::shared_ptr<aditof::Frame> droppedFrame;
        m_queue.try_dequeue(droppedFrame);
        m_frames_lost++;
    }

    m_queue.enqueue(frame);
}

void ADIController::captureFrames() {
    while (!m_stopFlag.load()) {

        if (m_preview_rate ==
            1) { // Allow the viewer to request frames as needed
            std::unique_lock<std::mutex> lock(m_requestMutex);
            m_requestCv.wait(lock,
                             [&] { return m_frameRequested || m_stopFlag; });
        }

        if (m_stopFlag) {
            panicCount = 0;
            break;
        }

        auto camera = m_cameras[static_cast<unsigned int>(m_cameraInUse)];
        auto frame = std::make_shared<aditof::Frame>();
        auto fg = frame.get();
        aditof::Status status = camera->requestFrame(fg);
        if (status != aditof::Status::OK) {
            if (ignoreSdkErrors) {
                enqueueFrameWithOverflowPolicy(frame);
                m_frameRequested = false;
                continue;
            }
            LOG(ERROR)
                << "requestFrame failed with SDK error, stopping stream.";
            panicStop = true;
            enqueueFrameWithOverflowPolicy(frame);
            m_frameRequested = false;
            break;
        }

        m_frame_counter++;
        static uint32_t local_frame_counter;

        if (m_frame_counter == 0) {
            local_frame_counter = 0;
        }

        local_frame_counter++;
        auto currentTime = std::chrono::steady_clock::now();
        if (m_last_frame_time.time_since_epoch().count() != 0) {
            std::chrono::duration<double> elapsed =
                currentTime - m_last_frame_time;
            if (elapsed.count() > 0.0) {
                // Clamp to the configured frame rate: timing jitter or a
                // burst of buffered frames can produce instant_fps well above
                // the sensor maximum, causing the reported FPS to spike.
                const float max_fps = (m_frame_rate > 0)
                                          ? static_cast<float>(m_frame_rate)
                                          : 120.0f;
                const float instant_fps = std::min(
                    static_cast<float>(1.0 / elapsed.count()), max_fps);
                if (!m_fps_ema_initialized) {
                    m_fps_ema = instant_fps;
                    m_fps_ema_initialized = true;
                } else {
                    m_fps_ema = (m_fps_ema_alpha * instant_fps) +
                                ((1.0f - m_fps_ema_alpha) * m_fps_ema);
                }
                m_framerate = m_fps_ema;
            }
        }
        m_last_frame_time = currentTime;

        aditof::Metadata *metadata = nullptr;
        status = frame->getData("metadata", (uint16_t **)&metadata);
        if (status == aditof::Status::OK && metadata != nullptr) {
            if (m_prev_frame_number == static_cast<uint32_t>(-1)) {
                // First frame – seed tracking to avoid false frame-loss count
                m_current_frame_number = metadata->frameNumber;
                m_prev_frame_number = metadata->frameNumber - 1;
            }
            calculateFrameLoss(metadata->frameNumber, m_prev_frame_number,
                               m_current_frame_number);
        }

        if (!shouldDropFrame(m_frame_counter)) {
            enqueueFrameWithOverflowPolicy(frame);
        } else if (m_preview_rate < m_user_preview_rate &&
                   m_queue.size() < ADI_CONTROLLER_MAX_FRAME_QUEUE_SIZE / 2) {
            // Viewer is keeping up (queue below half): recover immediately
            // back to the rate set with setPreviewRate() (e.g. Preview).
            m_preview_rate = m_user_preview_rate.load();
            LOG(INFO) << "Display rate restored to " << m_preview_rate
                      << " FPS";
        }

        m_frameRequested = false;
    }
}

bool ADIController::OutputDeltaTime(uint32_t frameNumber) {
    auto now = std::chrono::steady_clock::now();

    // Add current frame to history
    m_frame_history.push_back({frameNumber, now});

    // Remove samples older than the observation window
    auto cutoff_time = now - std::chrono::milliseconds(static_cast<long long>(
                                 m_frame_drop_window_ms));
    while (!m_frame_history.empty() &&
           m_frame_history.front().timestamp < cutoff_time) {
        m_frame_history.pop_front();
    }

    // Need at least 2 samples to detect drops
    if (m_frame_history.size() < 2) {
        return false;
    }

    // Calculate expected vs. actual frame counts
    uint32_t first_frame = m_frame_history.front().frame_number;
    uint32_t last_frame = m_frame_history.back().frame_number;
    // Account for the fusion frameNumber step (2) so the expected count matches
    // the delivered-frame cadence.
    const uint32_t step = m_frame_number_step ? m_frame_number_step : 1;
    uint32_t expected_frames =
        (last_frame - first_frame) / step + 1; // +1 includes both endpoints
    uint32_t actual_frames = static_cast<uint32_t>(m_frame_history.size());

    // Avoid division by zero
    if (expected_frames == 0) {
        return false;
    }

    // Calculate percentage of dropped frames
    uint32_t dropped_frames = expected_frames - actual_frames;
    double drop_percentage = static_cast<double>(dropped_frames) /
                             static_cast<double>(expected_frames);

    // Return true if drop percentage exceeds threshold
    return drop_percentage > m_frame_drop_threshold;
}

bool ADIController::shouldDropFrame(uint32_t frameNum) {
    if (m_frame_rate == 0) {
        m_frame_rate = 10; // Prevent error, fake frame rate.
        LOG(ERROR) << "m_frame_rate == 0 -> Using a default frame rate of "
                   << m_frame_rate;
    }
    uint32_t out_idx_this = (frameNum * m_preview_rate) / m_frame_rate;
    uint32_t out_idx_next = ((frameNum + 1) * m_preview_rate) / m_frame_rate;
    return (out_idx_this == out_idx_next);
}

aditof::Status ADIController::getFramesLost(uint32_t &framesLost) {
    framesLost = m_frames_lost;

    return aditof::Status::OK;
}

aditof::Status ADIController::getFrameRate(uint32_t &fps) {
    fps = static_cast<uint32_t>(std::round(m_framerate));

    return aditof::Status::OK;
}

aditof::Status ADIController::getFramesReceived(uint32_t &framesRecevied) {
    framesRecevied = static_cast<uint32_t>(m_frame_counter);

    return aditof::Status::OK;
}

aditof::Status ADIController::setPreviewRate(uint32_t frameRate,
                                             uint32_t previewRate) {

    if (frameRate == 0 || previewRate == 0) {
        LOG(ERROR) << "Frame rate and preview rate cannot be zero.";
        return aditof::Status::GENERIC_ERROR;
    }
    m_user_preview_rate = previewRate;
    m_preview_rate = previewRate;
    m_frame_rate = frameRate;

    LOG(INFO) << "Preview rate set to " << m_preview_rate
              << " FPS (Frame rate: " << m_frame_rate << " FPS)";

    return aditof::Status::OK;
}

bool ADIController::getPreviewStatus() {

    return m_preview_rate != m_frame_rate;
}

aditof::Status ADIController::requestFrameOffline(uint32_t index) {

    if (m_stopFlag.load()) {
        //PRB25
        //LOG(ERROR) << "Camera is stopped, cannot request frame.";
        //return aditof::Status::GENERIC_ERROR;
    }

    std::unique_lock<std::mutex> lock(m_requestMutex);
    m_requestCv.wait(lock, [&] { return m_frameRequested || m_stopFlag; });

    auto camera = m_cameras[static_cast<unsigned int>(m_cameraInUse)];
    auto frame = std::make_shared<aditof::Frame>();
    auto fg = frame.get();
    aditof::Status status = camera->requestFrame(fg, index);

    m_frame_counter++;

    aditof::Metadata *metadata = nullptr;
    status = frame->getData("metadata", (uint16_t **)&metadata);
    if (status == aditof::Status::OK && metadata != nullptr) {
        calculateFrameLoss(metadata->frameNumber, m_prev_frame_number,
                           m_current_frame_number);
    }

    enqueueFrameWithOverflowPolicy(frame);
    m_frameRequested = false;

    return aditof::Status::OK;
}

int ADIController::getCameraInUse() const { return m_cameraInUse; }