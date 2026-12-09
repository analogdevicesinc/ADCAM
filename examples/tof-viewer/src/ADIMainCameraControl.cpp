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

#include "ADIMainWindow.h"
#include "ADIOpenFile.h"
#include "aditof/adsd3500_hardware_interface.h"
#include "aditof/status_definitions.h"
#include "aditof/system.h"
#include "aditof/version.h"
#include <aditof/log.h>
#include <chrono>
#include <iostream>
#include <thread>

#if defined(_WIN32) || defined(__WIN32__) || defined(WIN32)
#include "psapi.h"
#include <io.h>
#include <windows.h>
/* TODO : Remove <experimental/filesystem> when updating to C++17 or newer */
#define _SILENCE_EXPERIMENTAL_FILESYSTEM_DEPRECATION_WARNING
#include <experimental/filesystem>
namespace fs = std::experimental::filesystem;
#define PATH_SEPARATOR "\\"
#else
#include "filesystem.hpp"
namespace fs = ghc::filesystem;
#include <limits.h>
#define MAX_PATH PATH_MAX
#define PATH_SEPARATOR "/"
#endif

using namespace adiMainWindow;

void ADIMainWindow::InitCamera(std::string filePath) {
    setIsWorking(true);
    struct WorkingGuard {
        ADIMainWindow *owner;
        ~WorkingGuard() { owner->setIsWorking(false); }
    } working_guard{this};

    if (m_view_instance != NULL) { //Reset current imager
        LOG(INFO) << "Imager is reseting.";
        m_view_instance.reset();
        LOG(INFO) << "Reset successful.";
    }

    std::string version = aditof::getApiVersion();
    LOG(INFO) << "Preparing camera. Please wait...\n";

    // For offline mode, always enable all display types
    // The viewer threads will check metadata/config per-frame to decide processing
    // For live mode, set enable flags to true initially (will be properly set after mode is configured)
    m_enable_ab_display = true;
    m_enable_depth_display = true;
    m_enable_xyz_display = true;
    m_enable_rgb_display = true;

    // Initially create with all displays enabled (will be updated after mode is set)
    m_view_instance = std::make_shared<adiviewer::ADIView>(
        std::make_shared<adicontroller::ADIController>(m_cameras_list),
        "ToFViewer " + version, m_enable_ab_display, m_enable_depth_display,
        m_enable_xyz_display, m_enable_rgb_display);

    if (!m_off_line) {
        m_cameras_list.clear();
        _cameraModes.clear();
        m_cameraModesDropDown.clear();
        m_cameraModesLookup.clear();
    }

    aditof::Status status = aditof::Status::OK;
    auto camera = GetActiveCamera(); //already initialized on constructor

    if (!camera) {
        LOG(ERROR) << "No cameras found!";
        return;
    }

    status = camera->initialize("");
    if (status != aditof::Status::OK) {
        LOG(ERROR) << "Could not initialize camera!";
        return;
    }

    if (!m_off_line) {

        aditof::CameraDetails cameraDetails;
        camera->getDetails(cameraDetails);
        camera->getAvailableModes(_cameraModes);
        sort(_cameraModes.begin(), _cameraModes.end());

        aditof::ImagerType imagerType = aditof::ImagerType::UNSET;
        camera->getImagerType(imagerType);
        std::vector<aditof::DepthAlgorithm> algorithms;
        camera->getSupportedDepthAlgorithms(algorithms);
        auto supports = [&algorithms](aditof::DepthAlgorithm a) {
            return std::find(algorithms.begin(), algorithms.end(), a) !=
                   algorithms.end();
        };
        m_standard_supported = supports(aditof::DepthAlgorithm::None);
        m_fusion_supported = supports(aditof::DepthAlgorithm::ModeFusion);
        m_lens_scatter_supported =
            supports(aditof::DepthAlgorithm::LensScatter);
        if (!m_fusion_supported) {
            m_dms_enabled = false;
        }
        // TEMPORARY (two depth compute libraries): the lens scatter build
        // alone has no None. Remove once one library has every algorithm.
        m_lens_scatter_enabled =
            m_lens_scatter_supported &&
            (m_lens_scatter_enabled || !m_standard_supported);
        m_short_range_modes.clear();
        m_long_range_modes.clear();

        for (uint32_t i = 0; i < (uint32_t)_cameraModes.size(); ++i) {
            aditof::DepthSensorModeDetails modeDetails;

            auto sensor = camera->getSensor();
            sensor->getModeDetails(_cameraModes.at(i), modeDetails);

            std::string s = std::to_string(_cameraModes.at(i));
            s = s + ":" + std::to_string(modeDetails.baseResolutionWidth) +
                "x" + std::to_string(modeDetails.baseResolutionHeight) + ",";
            if (!modeDetails.isPCM) {
                const uint8_t mode = modeDetails.modeNumber;
                const bool longRange = aditof::isLongRangeMode(
                    imagerType, mode, modeDetails.numberOfFrequencies,
                    modeDetails.processModeFlag);
                if (longRange) {
                    m_long_range_modes.insert(mode);
                } else if (aditof::isShortRangeMode(
                               imagerType, mode,
                               modeDetails.numberOfFrequencies,
                               modeDetails.processModeFlag)) {
                    m_short_range_modes.insert(mode);
                }
                s = s + (longRange ? "Long Range" : "Short Range");
            } else {
                s = s + "PCM";
            }
            m_cameraModesDropDown.emplace_back(modeDetails.modeNumber, s);
            m_cameraModesLookup[modeDetails.modeNumber] = s;
        }

        for (uint32_t i = 0; i < (uint32_t)_cameraModes.size(); i++) {
            m_cameraModes.emplace_back(i, _cameraModes.at(i));
        }
    } else {
        // Read the header and frame index now so a bad file is reported at
        // Open instead of playback silently not starting.
        std::string error;
        uint32_t frameCount = 0;
        auto playback = std::dynamic_pointer_cast<aditof::PlaybackInterface>(
            camera->getSensor());
        if (camera->setPlaybackFile(filePath) != aditof::Status::OK) {
            error = "Could not open the file.";
        } else if (camera->setMode(0) != aditof::Status::OK) {
            error = "Not a valid .adcam recording (bad or missing header).";
        } else if (!playback ||
                   playback->getFrameCount(frameCount) != aditof::Status::OK ||
                   frameCount == 0) {
            error = "The recording contains no frames.";
        }
        if (!error.empty()) {
            LOG(ERROR) << filePath << ": " << error;
            std::lock_guard<std::mutex> lock(m_offline_open_error_mutex);
            m_offline_open_error = error;
            return;
        }
    }
    m_cameraWorkerDone = true;
    m_is_open_device = true;
}

void ADIMainWindow::UpdateOfflineFrameTypeAvailability() {
    // For offline mode, check what frame types are actually available
    // by requesting a frame and checking its metadata
    if (!m_off_line || !GetActiveCamera()) {
        return;
    }

    aditof::Frame frame;
    if (GetActiveCamera()->requestFrame(&frame) == aditof::Status::OK) {
        aditof::Metadata *metadata = nullptr;
        if (frame.getData("metadata", (uint16_t **)&metadata) ==
                aditof::Status::OK &&
            metadata != nullptr) {
            // Check config to determine which displays should be enabled
            // For depth, check if data exists (bitsInDepth may be 0 for ISP-computed modes)
            m_enable_depth_display = frame.haveDataType("depth");
            m_enable_ab_display = (metadata->bitsInAb != 0);
            // XYZ availability is based on xyzEnabled flag in metadata
            m_enable_xyz_display = (metadata->xyzEnabled != 0);
            // RGB availability is based on frame data type
            m_enable_rgb_display = frame.haveDataType("rgb");

            LOG(INFO) << "Offline frame types available: depth="
                      << m_enable_depth_display << " ab=" << m_enable_ab_display
                      << " xyz=" << m_enable_xyz_display
                      << " rgb=" << m_enable_rgb_display
                      << " (from metadata: bitsInDepth="
                      << (int)metadata->bitsInDepth
                      << " bitsInAb=" << (int)metadata->bitsInAb
                      << " xyzEnabled=" << (int)metadata->xyzEnabled << ")";
        }
    }
}

bool ADIMainWindow::IsValidFusionPair() const {
    if (!FusionUsesSecondMode()) {
        const uint8_t first = static_cast<uint8_t>(m_mode_selection);
        return m_long_range_modes.count(first) > 0 ||
               m_short_range_modes.count(first) > 0;
    }
    return std::any_of(m_fusion_partners.begin(), m_fusion_partners.end(),
                       [this](const std::pair<int, std::string> &p) {
                           return p.first == m_dms_second_mode_selection;
                       });
}

void ADIMainWindow::UpdateFusionPartners() {
    m_fusion_partners.clear();
    auto camera = GetActiveCamera();
    // The SDK logs an error for a mode the camera does not have.
    if (!camera || !FusionUsesSecondMode() ||
        m_cameraModesLookup.count(m_mode_selection) == 0) {
        return;
    }
    std::set<std::pair<uint8_t, std::string>> partners;
    camera->getModeFusionPartners(
        static_cast<aditof::ModeFusionMethod>(m_fusion_method_selection),
        static_cast<uint8_t>(m_mode_selection), partners);
    for (const auto &p : partners) {
        m_fusion_partners.emplace_back(p.first, m_cameraModesLookup[p.first]);
    }
    if (!m_fusion_partners.empty() && !IsValidFusionPair()) {
        m_dms_second_mode_selection = m_fusion_partners.front().first;
    }
}

bool ADIMainWindow::FusionUsesSecondMode() const {
    return m_fusion_method_selection !=
           static_cast<int32_t>(aditof::ModeFusionMethod::LrInvalidation);
}

bool ADIMainWindow::IsValidLensScatterMode() {
    auto camera = GetActiveCamera();
    if (!camera) {
        return false;
    }
    aditof::DepthSensorModeDetails details;
    if (camera->getSensor()->getModeDetails(
            static_cast<uint8_t>(m_mode_selection), details) !=
        aditof::Status::OK) {
        return false;
    }
    return !details.isPCM;
}

bool ADIMainWindow::PrepareCamera(uint8_t mode) {
    aditof::Status status = aditof::Status::OK;
    std::vector<aditof::FrameDetails> frameTypes;

    const bool fusion = !m_off_line && m_dms_enabled;
    if (fusion) {
        UpdateFusionPartners();
    }
    if (fusion && !IsValidFusionPair()) {
        LOG(ERROR) << "Mode Fusion: the selected modes are not valid for the "
                      "chosen fusion method";
        return false;
    }

    // Write any params staged by the control window's Modify button into each
    // mode's config before the mode is set, so the edited INI is applied.
    if (!m_pending_modified_by_mode.empty()) {
        for (auto &entry : m_pending_modified_by_mode) {
            GetActiveCamera()->setFrameProcessParams(
                entry.second, static_cast<int32_t>(entry.first));
        }
        m_pending_modified_by_mode.clear();
    }

    // Mode Fusion and Lens Scatter are mutually exclusive; their params are
    // kept apart and only the selected one is applied.
    if (!m_off_line && m_lens_scatter_supported) {
        status = GetActiveCamera()->setLensScatterCompensation(
            m_lens_scatter_enabled && !fusion);
        if (status != aditof::Status::OK) {
            LOG(ERROR) << "Could not set lens scatter compensation!";
            return false;
        }
    }

    if (fusion) {
        // LR invalidation fuses a single mode, so it has no second mode.
        const uint8_t second =
            FusionUsesSecondMode()
                ? static_cast<uint8_t>(m_dms_second_mode_selection)
                : mode;
        aditof::ModeFusionConfig fusionConfig;
        fusionConfig.method =
            static_cast<aditof::ModeFusionMethod>(m_fusion_method_selection);
        fusionConfig.firstMode = mode;
        fusionConfig.secondMode = second;
        status = GetActiveCamera()->setModeFusion(fusionConfig);
        if (status != aditof::Status::OK) {
            LOG(ERROR) << "Could not start mode fusion!";
            return false;
        }
        m_dms_active_second_mode = second;
    } else {
        status = GetActiveCamera()->setMode(mode);
        if (status != aditof::Status::OK) {
            LOG(ERROR) << "Could not set camera mode!";
            return false;
        }
    }
    if (mode == m_last_mode) {
        if (!m_modified_ini_params.empty()) {
            if (m_use_modified_ini_params) {
                status = GetActiveCamera()->setFrameProcessParams(
                    m_modified_ini_params, mode);
                if (status != aditof::Status::OK) {
                    LOG(ERROR) << "Could not set ini params";
                } else {
                    LOG(INFO) << "Using user defined ini parameters.";
                    m_use_modified_ini_params = false;
                    m_modified_ini_params.clear();
                }
            }
        }
    } else {
        m_use_modified_ini_params = false;
        m_ini_params.clear();
        m_ini_by_mode.clear();
        m_modified_ini_params.clear();
        m_last_mode = mode;
    }

    aditof::CameraDetails camDetails;
    status = GetActiveCamera()->getDetails(camDetails);
    //int32_t totalCaptures = camDetails.frameType.totalCaptures;

    // For live mode, check what frame types are actually available based on config
    if (!m_off_line) {
        bool hasDepth = false, hasAB = false, hasXYZ = false, hasRGB = false;
        for (const auto &detail : camDetails.frameType.dataDetails) {
            if (detail.type == "depth")
                hasDepth = true;
            else if (detail.type == "ab")
                hasAB = true;
            else if (detail.type == "xyz")
                hasXYZ = true;
            else if (detail.type == "rgb")
                hasRGB = true;
        }

        m_enable_depth_display = hasDepth;
        m_enable_ab_display = hasAB;
        m_enable_xyz_display = hasXYZ;
        m_enable_rgb_display = hasRGB;

        LOG(INFO) << "Live mode frame types: depthEnabled=" << (int)hasDepth
                  << " abEnabled=" << (int)hasAB
                  << " xyzEnabled=" << (int)hasXYZ
                  << " rgbEnabled=" << (int)hasRGB;
    }

    // For offline mode, recreate viewer with all frame types enabled
    // The threads will check metadata per-frame to decide if processing is needed
    status = GetActiveCamera()->adsd3500GetFrameRate(m_fps_expected);
    SetRenderRate(m_fps_expected);

    if (m_enable_preview) {
        m_view_instance->m_ctrl->setPreviewRate(
            m_fps_expected, m_view_instance->m_ctrl->PREVIEW_FRAME_RATE);
    } else {
        m_view_instance->m_ctrl->setPreviewRate(m_fps_expected, m_fps_expected);
    }

    if (!m_view_instance->getUserABMaxState()) {
        std::string value;
        GetActiveCamera()->getSensor()->getControl("abBits", value);
        m_view_instance->setABMaxRange(value);
    }

    // Program the camera with cfg passed, set the mode by writing to 0x200 and start the camera
    status = GetActiveCamera()->start();
    if (status != aditof::Status::OK) {
        LOG(ERROR) << "Could not start camera!";
        return false;
    }

    // For offline mode, check what frame types are actually available
    if (m_off_line) {
        UpdateOfflineFrameTypeAvailability();
    }

    LOG(INFO) << "Camera ready.";
    m_cameraWorkerDone = true;
    m_tof_image_pos_y = -1.0f;
    return true;
}

void ADIMainWindow::CameraPlay(int modeSelect, int viewSelect) {
    ImGuiWindowFlags
        overlayFlags = /*ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar |*/
        ImGuiWindowFlags_NoResize | /*ImGuiWindowFlags_AlwaysAutoResize |*/
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoBringToFrontOnFocus;

    //const bool imageIsHovered = ImGui::IsItemHovered();

    if (m_view_instance == nullptr) {
        return;
    }

    if (m_view_instance->m_ctrl->hasCamera()) {
        // Mode switch or starup
        if (m_mode_select_changed != modeSelect || m_capture_separate_enabled ||
            !m_is_playing) {
            if (m_mode_select_changed != modeSelect) {
                m_view_instance->m_ctrl->StopCapture();
            }

            if (!PrepareCamera(modeSelect)) {
                LOG(ERROR) << "PrepareCamera failed, stopping stream.";
                CameraStop();
                return;
            }
            OpenGLCleanUp();
            InitOpenGLABTexture();
            InitOpenGLDepthTexture();
            InitOpenGLPointCloudTexture();
#ifdef WITH_RGB_SUPPORT
            InitOpenGLRGBTexture();
#endif

            if (!m_off_line) {
                // Only two-frame fusion advances frameNumber by 2 per output.
                m_view_instance->m_ctrl->setModeFusionEnabled(
                    m_dms_enabled && FusionUsesSecondMode());
                m_view_instance->m_ctrl->StartCapture(m_fps_expected);
                m_view_instance->m_ctrl->requestFrame();
            } else { // Offline: Always get the first frame
                if (m_offline_change_frame) {
                    m_view_instance->m_ctrl->requestFrame();
                    m_view_instance->m_ctrl->requestFrameOffline(
                        m_off_line_frame_index);
                    m_offline_change_frame = false;
                }
            }
            m_capture_separate_enabled = false;
            m_mode_select_changed = modeSelect;

        } else if (m_view_selection_changed != viewSelect) {
            m_view_selection_changed = viewSelect;
            OpenGLCleanUp();
            InitOpenGLABTexture();
            InitOpenGLDepthTexture();
            InitOpenGLPointCloudTexture();
        }
    }

    std::shared_ptr<aditof::Frame> frame;
    if (synchronizeVideo(frame) >= 0) {
        if (frame != nullptr) {

            bool diverging = false;
            aditof::Metadata *metadata = nullptr;
            aditof::Status status =
                frame->getData("metadata", (uint16_t **)&metadata);
            if (status == aditof::Status::OK && metadata != nullptr) {
                diverging = m_view_instance->m_ctrl->OutputDeltaTime(
                    metadata->frameNumber);

                //LOG(INFO) << "Diverging: " << diverging;
            }

            // Check what frame types are available based on metadata config
            bool haveAB, haveDepth, haveXYZ, haveRGB;
            if (m_off_line) {
                // Offline: use cached availability from UpdateOfflineFrameTypeAvailability()
                haveAB = m_enable_ab_display && frame->haveDataType("ab");
                haveDepth =
                    m_enable_depth_display && frame->haveDataType("depth");
                haveXYZ = m_enable_xyz_display && frame->haveDataType("xyz");
#ifdef WITH_RGB_SUPPORT
                haveRGB = frame->haveDataType("rgb");
#else
                haveRGB = false;
#endif
            } else {
                // Live mode: For AB and XYZ, check config. For depth, always show if data exists
                // (bitsInDepth may be 0 for ISP-computed depth modes)
                if (metadata != nullptr) {
                    haveDepth = frame->haveDataType("depth");
                    haveAB =
                        (metadata->bitsInAb != 0) && frame->haveDataType("ab");
                    haveXYZ = (metadata->xyzEnabled != 0) &&
                              frame->haveDataType("xyz");
                } else {
                    // Fallback if metadata not available
                    haveAB = frame->haveDataType("ab");
                    haveDepth = frame->haveDataType("depth");
                    haveXYZ = frame->haveDataType("xyz");
                }
#ifdef WITH_RGB_SUPPORT
                haveRGB = frame->haveDataType("rgb");
#else
                haveRGB = false;
#endif
            }

            UpdateFramePaneLayout();

            if (IsPaneVisible(FramePane::Depth)) {
                if (haveDepth) {
                    DisplayDepthWindow(overlayFlags);
                } else {
                    DisplayUnavailableWindow(FramePane::Depth, "Depth",
                                             m_depth_position, overlayFlags);
                }
            }
            if (IsPaneVisible(FramePane::AB)) {
                if (haveAB) {
                    DisplayActiveBrightnessWindow(overlayFlags);
                } else {
                    DisplayUnavailableWindow(FramePane::AB, "AB", m_ab_position,
                                             overlayFlags);
                }
            }
#ifdef WITH_RGB_SUPPORT
            if (IsPaneVisible(FramePane::RGB)) {
                if (haveRGB) {
                    DisplayRGBWindow(overlayFlags);
                } else {
                    DisplayUnavailableWindow(FramePane::RGB, "RGB",
                                             m_rgb_position, overlayFlags);
                }
            }
#endif
            if (IsPaneVisible(FramePane::PointCloud)) {
                if (haveXYZ) {
                    DisplayPointCloudWindow(overlayFlags);
                } else {
                    DisplayUnavailableWindow(FramePane::PointCloud,
                                             "Point Cloud", m_xyz_position,
                                             overlayFlags);
                }
            }
            DisplayInfoWindow(overlayFlags, diverging);
            DisplayControlWindow(overlayFlags, haveAB, haveDepth, haveXYZ);
            if (haveDepth && IsPaneVisible(FramePane::Depth)) {
                DepthLinePlot(overlayFlags);
            }
        }
    }
}

void ADIMainWindow::CameraStop() {
    if (m_view_instance) {
        if (m_view_instance->m_ctrl) {
            OpenGLCleanUp();
            m_view_instance->m_ctrl->StopCapture();
            m_view_instance->m_ctrl->panicStop = false;
        }
    }
    if (initCameraWorker.joinable()) {
        initCameraWorker.join();
        m_cameraModes.clear();
        _cameraModes.clear();
    }
    m_focused_once = false;
    m_capture_separate_enabled = true;
    m_set_ab_win_position_once = true;
    m_set_depth_win_position_once = true;
    m_set_point_cloud_position_once = true;
    m_is_playing = false;
    m_fps_frame_received = 0;
    m_off_line_frame_index = 0;
}

void ADIMainWindow::CloseCamera() {
    CameraStop();
    if (initCameraWorker.joinable()) {
        initCameraWorker.join();
        m_cameraModes.clear();
        _cameraModes.clear();
    }
    if (m_view_instance) {
        m_view_instance->cleanUp();
        m_view_instance.reset();
    }
    m_callback_initialized = false;
    m_cameraWorkerDone = false;
    m_is_open_device = false;
    RefreshDevices();
}

void ADIMainWindow::RefreshDevices() {

    m_cameraWorkerDone = false;
    m_cameraModes.clear();
    _cameraModes.clear();
    if (initCameraWorker.joinable()) {
        initCameraWorker.join();
    }

    m_selected_device_index = -1;
    m_connected_devices.clear();
    m_configFiles.clear();
    m_cameras_list.clear();

    aditof::Status status;
    if (m_off_line) {
        status = m_system.getCameraList(m_cameras_list, "offline:");
        if (status != aditof::Status::OK) {
            LOG(WARNING) << "Unable to get Offline camera list.";
        } else {
            for (size_t ix = 0; ix < m_cameras_list.size(); ++ix) {
                m_connected_devices.emplace_back(ix, "ToF Camera " +
                                                         std::to_string(ix));
            }
        }
    } else {

        status = m_system.getCameraList(m_cameras_list);
        if (status != aditof::Status::OK) {
            LOG(WARNING) << "Unable to get Camera list.";
        }
#if HAS_NETWORK
        if (!m_skip_network_cameras && !m_cameraIp.empty()) {
            // Add network camera - reuse the same list instead of calling getCameraList again
            std::vector<std::shared_ptr<aditof::Camera>> networkCameras;
            m_system.getCameraList(networkCameras, m_cameraIp + m_ip_suffix);
            // Append network cameras to the existing list
            m_cameras_list.insert(m_cameras_list.end(), networkCameras.begin(),
                                  networkCameras.end());
        }
#endif // HAS_NETWORK                                                          \
    // Build the connected devices list once after collecting all cameras
        for (size_t ix = 0; ix < m_cameras_list.size(); ++ix) {
            m_connected_devices.emplace_back(ix, "ToF Camera " +
                                                     std::to_string(ix));
        }
    }

    if (!m_connected_devices.empty()) {
        //Search for configuration files with .json extension
        m_config_selection = -1;
        fs::path _currPath = fs::current_path();
        std::vector<std::string> files;
        getFilesList(_currPath.string(), "*.json", files, false);

        for (size_t fileCnt = 0; fileCnt < files.size(); fileCnt++) {
            m_configFiles.emplace_back(fileCnt, files[fileCnt]);
        }

        if (!m_configFiles.empty() && m_config_selection == -1) {
            m_config_selection = 0;
        }
    }
}

void ADIMainWindow::HandleInterruptCallback() {
    aditof::SensorInterruptCallback cb = [this](aditof::Adsd3500Status status) {
        LOG(WARNING) << "status: " << status;
        ImGui::Begin("Interrupt");
        ImGui::Text("%i", (int32_t)status);
        ImGui::End();
    };
    aditof::Status ret_status = aditof::Status::OK;
    auto camera = GetActiveCamera();
    if (!camera) {
        return;
    }
    auto adsd3500Sensor =
        std::dynamic_pointer_cast<aditof::Adsd3500HardwareInterface>(
            camera->getSensor());
    if (!adsd3500Sensor) {
        LOG(WARNING) << "ADSD3500 hardware interface not available "
                        "(playback mode or unsupported sensor) - interrupt "
                        "callbacks unavailable";
        return;
    }
    ret_status = adsd3500Sensor->adsd3500_register_interrupt_callback(cb);
    if (ret_status != aditof::Status::OK) {
        LOG(ERROR) << "Could not register interrupt callback";
        return;
    }
}