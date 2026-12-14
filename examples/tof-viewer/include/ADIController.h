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

#ifndef ADICONTROLLER_H
#define ADICONTROLLER_H

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <thread>

#include <aditof/camera.h>
#include <aditof/depth_sensor_interface.h>
#include <aditof/frame.h>
#include <aditof/system.h>
#include <chrono>

#include "safequeue.h"

namespace adicontroller {

/**
 * @brief Controller for managing camera capture, playback, and recording operations.
 * 
 * Handles frame acquisition, mode selection, recording/playback workflows,
 * and frame drop detection for Time-of-Flight cameras.
 */
class ADIController {
  public:
    /**
		* @brief	Constructor. Creates instance of main frame pointer and the first camera in the bus
		*/
    ADIController(std::vector<std::shared_ptr<aditof::Camera>> camerasList);

    /**
		* @brief	Controller destructor
		*/
    ~ADIController();

    /**
		* @brief	Start capture thread
		*/
    /**
     * @brief Starts frame capture at the specified frame rate.
     * @param[in] frameRate Desired capture rate in frames per second.
     */
    void StartCapture(const uint32_t frameRate);

    /**
		* @brief	Stops capture thread
		*/
    /**
     * @brief Stops the active frame capture session.
     */
    void StopCapture();

    /**
     * @brief Request a specific frame from offline playback
     * @param[in] index Frame index to retrieve from recorded file
     * @return Status indicating success or failure
     */
    aditof::Status requestFrameOffline(uint32_t index);

    /**
     * @brief			  Set the camera index for active camera
     * @param cameraIndex	Index of camera in SDK system camera list
     */
    void setCamera(const int cameraIndex) { m_cameraInUse = cameraIndex; }

    /**
		 * @brief	Deprecated. There is another getMode from SDK.
		 *			We may keep this in case needed for future
		 *			imagers.
		 */
    std::string getMode() const;

    /**
		* @brief			Set the camera mode, directly to SDK.
		* @param	mode	Name of mode declared on SDK
		*/
    void setMode(const uint8_t &mode);

    /**
		* @brief	Get camera temperature
		*/
    std::pair<float, float> getTemperature();

    /**
		* @brief			Start recording video.
		* @param fileName	User sets a file name, along with its file extension
		* @param height	    Height in pixels, gathered from current camera mode
		* @param width	    Width in pixels, gathered from curren camera mode
		* @param seconds	Number of seconds to record
		*/
    void startRecording(const std::string &fileName, unsigned int height,
                        unsigned int width, unsigned int seconds);

    /**
		* @brief	Stops current recording
		*/
    void stopRecording();

    /**
		* @brief				Opens a currently saved recording and plays it back
		* @param	fileName	Chosen recording file name
		*/
    int setPlaybackFile(const std::string &fileName);

    /**
		* @brief	Stops current playback recording
		*/
    void stopPlayback();

    /**
		* @brief Flag indicating that playback has finished.
		*		 It is used to stop playback thread.
		*/
    bool playbackFinished() const;

    /**
		* @brief Flag indicating that current recording is
		*        finished. It is used to stop recording
		*        thread.
		*/
    bool recordingFinished() const;

    /**
		* @brief Flag indicating that current video has
		*        been paused.
		*/
    bool playbackPaused() const;

    /**
		* @brief Pause current video playback
		*/
    void pausePlayback(bool paused) const;

    /**
		* @brief Gets the first or next frame.
     * @return Shared pointer to the frame object, or nullptr if unavailable
		*/
    std::shared_ptr<aditof::Frame> getFrame();

    /**
		* @brief Requesting the SDK for a frame.
     * @return True if frame request was successful, false otherwise
		*/
    bool requestFrame();

    /**
		* @brief Flag indicating the existance of any
		*        camera in the system
     * @return True if camera is available, false otherwise
		*/
    bool hasCamera() const;

    //int getRange() const;

    /**
		* @brief Get the maximum camera range.
     * @return Maximum range value in millimeters
		*/
    int getRangeMax() const;

    /**
		* @brief Get the minimum camera range.
     * @return Minimum range value in millimeters
		*/
    int getRangeMin() const;

    /**
		* @brief Gets camera bit counts.
     * @return Number of bits per pixel
		*/
    int getbitCount() const;

    /**
    * @brief Gets camera in use.
    * @return Index of currently active camera
    */
    int getCameraInUse() const;

    /**
     * @brief Output delta time information for frame timing analysis
     * @param[in] frameNumber Frame number to analyze
     * @return True if frame drop percentage exceeds threshold over observation window, false otherwise
     * 
     * Tracks a rolling window of recent frames with their metadata frame numbers.
     * Detects frame drops by comparing expected vs. actual frame counts:
     *   - expected_frames = (last_frame_number - first_frame_number) + 1
     *   - actual_frames = number of samples in history
     *   - drop_percentage = (expected - actual) / expected
     * 
     * Returns true when drop_percentage > m_frame_drop_threshold over the
     * m_frame_drop_window_ms time period (default: 10% over 2 seconds)
     */
    bool OutputDeltaTime(uint32_t frameNumber);

    /**
     * @brief Get current frame rate
     * @param[out] fps Reference to store frames per second value
     * @return Status indicating success or failure
     */
    aditof::Status getFrameRate(uint32_t &fps);

    /**
     * @brief Get total number of frames received
     * @param[out] framesRecevied Reference to store frame count
     * @return Status indicating success or failure
     */
    aditof::Status getFramesReceived(uint32_t &framesRecevied);

    /**
     * @brief Set frame rate and preview rate for capture
     * @param[in] frameRate Target capture frame rate in FPS
     * @param[in] previewRate Preview update rate (1 = every frame) [default: 1]
     * @return Status indicating success or failure
     */
    aditof::Status setPreviewRate(uint32_t frameRate, uint32_t previewRate = 1);

    /**
     * @brief Get preview rate status
     * @return Status indicating preview mode on or off
     */
    bool getPreviewStatus();

    /**
     * @brief Set queue overflow behavior at runtime
     * @param[in] enable True: drop oldest frame when queue is full, False: keep legacy unbounded enqueue
     */
    void setDropOldestWhenQueueFull(bool enable);

    /**
     * @brief Get queue overflow behavior
     * @return True if drop-oldest-on-full behavior is enabled
     */
    bool getDropOldestWhenQueueFull() const;

    /**
     * @brief Get number of frames lost during capture
     * @param[out] framesLost Reference to store lost frame count
     * @return Status indicating success or failure
     */
    aditof::Status getFramesLost(uint32_t &framesLost);

    /**
     * @brief Reflect SR/LR mode fusion in the frame-loss/drop calculations.
     *        When enabled, each delivered frame consumes two sensor frames, so
     *        the embedded frameNumber advances by 2; without this the loss
     *        counter reports ~50% false loss.
     * @param[in] enabled True when mode fusion (DMS) is active.
     */
    void setModeFusionEnabled(bool enabled) {
        m_frame_number_step = enabled ? 2u : 1u;
    }

    /** @brief List of available cameras */
    std::vector<std::shared_ptr<aditof::Camera>> m_cameras;

    /** @brief Emergency stop flag for immediate capture termination */
    bool panicStop = false;

    /** @brief When true, SDK errors in captureFrames() are suppressed (e.g. during load-config dialog) */
    bool ignoreSdkErrors = false;

    /** @brief Count of panic stop events triggered */
    size_t panicCount = 0;

    /** @brief Index of currently active camera (zero-based) */
    int m_cameraInUse;

  private:
    /**
		* @brief Sets a thread while capturing camera frames.
		*/
    void captureFrames();

    /**
     * @brief Calculate frame loss between current and previous frame
     * @param[in] frameNumber Current frame number from metadata
     * @param[in,out] prevFrameNumber Previous frame number reference
     * @param[in,out] currentFrameNumber Current frame number reference
     */
    void calculateFrameLoss(const uint32_t frameNumber,
                            uint32_t &prevFrameNumber,
                            uint32_t &currentFrameNumber);

    /**
     * @brief Determine if frame should be dropped based on preview rate
     * @param[in] frameNum Frame number to evaluate
     * @return True if frame should be dropped, false if it should be kept
     */
    bool shouldDropFrame(uint32_t frameNum);

    /**
     * @brief Enqueue frame using currently selected overflow policy
     * @param[in] frame Frame to enqueue
     */
    void
    enqueueFrameWithOverflowPolicy(const std::shared_ptr<aditof::Frame> &frame);

  private:
    std::thread m_workerThread;
    std::atomic<bool> m_stopFlag;
    std::atomic<bool> m_dropOldestWhenQueueFull = false;
    SafeQueue<std::shared_ptr<aditof::Frame>> m_queue;
    std::mutex m_mutex;
    std::mutex m_requestMutex;
    std::condition_variable m_requestCv;
    bool m_frameRequested;
    std::shared_ptr<aditof::Frame> m_framePtr;
    float m_framerate = 0;
    uint32_t m_frame_counter;
    std::chrono::time_point<std::chrono::system_clock> m_fps_startTime;
    std::chrono::time_point<std::chrono::steady_clock> m_last_frame_time;
    bool m_fps_ema_initialized = false;
    float m_fps_ema = 0.0f;
    float m_fps_ema_alpha = 0.15f;
    // Rate set by setPreviewRate(); m_preview_rate may be throttled below it.
    std::atomic<uint32_t> m_user_preview_rate{0};
    std::atomic<uint32_t> m_preview_rate{0};
    uint32_t m_frame_rate;
    uint32_t m_frames_lost = 0;
    uint32_t m_prev_frame_number = -1;
    uint32_t m_current_frame_number = 0;
    // Sensor frameNumber increment between delivered frames: 1 normally, 2 when
    // mode fusion is enabled (each output consumes two sensor frames).
    uint32_t m_frame_number_step = 1;

    // Frame-drop detection state: rolling window tracking
    // Stores (frame_number, timestamp) pairs for recent frames
    struct FrameSample {
        uint32_t frame_number;
        std::chrono::steady_clock::time_point timestamp;
    };
    std::deque<FrameSample> m_frame_history;
    const double m_frame_drop_window_ms = 2000.0; // 2-second observation window
    const double m_frame_drop_threshold = 0.10;   // 10% drop triggers alert

  public:
    static const uint32_t PREVIEW_FRAME_RATE = 3;
};
} // namespace adicontroller
#endif
