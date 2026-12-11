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

/*                                                                              */
/********************************************************************************/

/**
 * @file main.cpp
 * @brief Data collection application for ADCAM Time-of-Flight camera system
 * 
 * This application captures a specified number of frames from the ToF camera
 * and saves them to disk in binary or other formats. Supports multiple camera
 * modes, frame rate control, and configuration file management.
 */

#include <aditof/camera.h>
#include <aditof/depth_sensor_interface.h>
#include <aditof/frame.h>
#include <aditof/frame_handler.h>
#include <aditof/system.h>
#include <aditof/version-kit.h>
#include <aditof/version.h>
#include <chrono>
#include <command_parser.h>
#include <ctime>
#include <fstream>

#include <aditof/log.h>
#include <cstring>
#define __STDC_FORMAT_MACROS 1
#include <algorithm>
#include <inttypes.h>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

enum : uint16_t {
    MAX_FILE_PATH_SIZE = 512,
};

using namespace aditof;

#ifdef _WIN32
/**
 * @brief Main entry point for data collection application
 * @param[in] argc Number of command line arguments
 * @param[in] argv Array of command line argument strings
 * @return 0 on success, non-zero on failure
 */
int main(int argc, char *argv[]);
#endif

static const char kUsagePublic[] =
    R"(Data Collect.
    Usage:
      data_collect 
      data_collect [--f <folder>] [--fps <frame rate>] [--n <ncapture>] [--m <mode>] [--ccb FILE] [--ip <ip>] [-scf <save-configuration-file>] [-lcf <load-configuration-file>]
      data_collect [--f <folder>] [--fps <frame rate>] [--n <ncapture>] [--m <mode>] [--lens-scatter] [-lcf <load-configuration-file>]
      data_collect [--f <folder>] [--fps <frame rate>] [--n <ncapture>] [--fuse <firstMode>[,<secondMode>]] [--fusion-method <srlr|lrinval|twolr>] [--lrinval-type <1-4>] [-lcf <load-configuration-file>]
      data_collect (-h | --help)

    Options:
      -h --help          Show this screen.
      --f <folder>       Output folder (max name 512) [default: ./]
      --fps <frame rate>   Frame rate in frames per second [default: 10]
      --n <ncapture>     Capture frame num. [default: 1]
      --m <mode>         Mode to capture data in. [default: 0]
      --lens-scatter     Lens scatter compensation (non-PCM mode).
                         Not with --fuse or --ip.
      --fuse <firstMode>[,<secondMode>]
                         Start mode fusion. Overrides --m.
                         Not supported with --ip.
      --fusion-method <srlr|lrinval|twolr>
                         srlr: one SR (0, 1, 3, 6) + one LR (7, 8) mode,
                               e.g. --fuse 0,7; frames arrive at fps/2
                         lrinval: one SR or LR mode, e.g. --fuse 7
                         twolr: two LR modes (7, 8) of equal
                                resolution, e.g. --fuse 7,7; frames
                                arrive at fps/2
                         [default: srlr]
      --lrinval-type <1-4>
                         lrinval criterion: 1 AB, 2 edge conf, 3 conf,
                         4 radial. [default: 1]
      --ccb <FILE>       The path to store CCB content
      --ip <ip>          Camera IP
      --scf <save-configuration-file>    Save current configuration to json file
      --lcf <load-configuration-file>    Load configuration from json file

    Note: --m argument supports index (0, 1, etc.) 

    Valid mode (--m) options are:
        0: short-range native
        1: long-range native
        2: short-range Qnative
        3: long-range Qnative
        4: pcm-native
        5: long-range mixed
        6: short-range mixed
)";

/**
 * @brief Parse a "<firstMode>[,<secondMode>]" fusion value
 * @param[in] value The argument value
 * @param[in] needPair True if two modes are required, false for a single mode
 * @param[out] firstMode The mode leading the fusion sequence
 * @param[out] secondMode The other mode of the pair (unchanged if single)
 * @return true if the value holds the expected number of mode numbers
 */
static bool parseFuseModes(const std::string &value, bool needPair,
                           uint8_t &firstMode, uint8_t &secondMode) {
    std::istringstream iss(value);
    int first = -1;
    int second = -1;
    if (!(iss >> first)) {
        return false;
    }
    if (needPair) {
        char comma = 0;
        if (!(iss >> comma >> second) || comma != ',') {
            return false;
        }
    }
    iss >> std::ws;
    if (!iss.eof() || first < 0 || first > 255 ||
        (needPair && (second < 0 || second > 255))) {
        return false;
    }
    firstMode = static_cast<uint8_t>(first);
    if (needPair) {
        secondMode = static_cast<uint8_t>(second);
    }
    return true;
}

/**
 * @brief Parse a fusion method name (srlr, lrinval, twolr)
 * @param[in] value The argument value
 * @param[out] method The parsed method
 * @return true if the name is known
 */
static bool parseFusionMethod(const std::string &value,
                              ModeFusionMethod &method) {
    if (value == "srlr") {
        method = ModeFusionMethod::SrLr;
    } else if (value == "lrinval") {
        method = ModeFusionMethod::LrInvalidation;
    } else if (value == "twolr") {
        method = ModeFusionMethod::TwoLrFrames;
    } else {
        return false;
    }
    return true;
}

/**
 * @brief Check a fusion pair against Camera::getModeFusionPartners()
 * @param[in] camera The initialized camera
 * @param[in] fusion The requested fusion; must use a second mode
 * @return true if secondMode can be fused with firstMode
 */
static bool isValidFusionPair(Camera &camera, const ModeFusionConfig &fusion) {
    std::set<std::pair<uint8_t, std::string>> partners;
    if (camera.getModeFusionPartners(fusion.method, fusion.firstMode,
                                     partners) != Status::OK) {
        return false;
    }
    std::string valid;
    for (const auto &p : partners) {
        if (p.first == fusion.secondMode) {
            return true;
        }
        valid += " " + std::to_string(p.first) + " (" + p.second + ")";
    }
    LOG(ERROR) << "Mode " << static_cast<int>(fusion.secondMode)
               << " cannot be fused with mode "
               << static_cast<int>(fusion.firstMode)
               << "; valid second modes:" << (valid.empty() ? " none" : valid);
    return false;
}

int main(int argc, char *argv[]) {
    std::map<std::string, struct Argument> command_map = {
        {"-h", {"--help", false, "", "", false}},
        {"-f", {"--f", false, "", ".", true}},
        {"-fps", {"--fps", false, "", "10", true}},
        {"-n", {"--n", false, "", "1", true}},
        {"-m", {"--m", false, "", "0", true}},
        {"-fuse", {"--fuse", false, "", "", true}},
        {"-fusion-method", {"--fusion-method", false, "", "srlr", true}},
        {"-lrinval-type", {"--lrinval-type", false, "", "1", true}},
        {"-lens-scatter", {"--lens-scatter", false, "", "", false}},
        {"-ip", {"--ip", false, "", "", true}},
        {"-ccb", {"--ccb", false, "", "", true}},
        {"-scf", {"--scf", false, "", "", true}},
        {"-lcf", {"--lcf", false, "", "", true}}};

    CommandParser command;
    std::string arg_error;

    command.parseArguments(argc, argv, command_map);

    if (argc == 1) {
        std::cout << kUsagePublic << std::endl;
        return -1;
    }

    int result = command.checkArgumentExist(command_map, arg_error);
    if (result != 0) {
        LOG(ERROR) << "Argument " << arg_error << " doesn't exist! "
                   << "Please check help menu.";
        return -1;
    }

    result = command.helpMenu();
    if (result == 1) {
        std::cout << kUsagePublic << std::endl;
        return -1;
    } else if (result == -1) {
        LOG(ERROR) << "Usage of argument -h/--help"
                   << " is incorrect! Help argument should be used alone!";
        return -1;
    }

    result = command.checkValue(command_map, arg_error);
    if (result != 0) {
        LOG(ERROR) << "Argument: " << command_map[arg_error].long_option
                   << " doesn't have assigned or default value!";
        LOG(INFO) << kUsagePublic;
        return -1;
    }

    result = command.checkMandatoryArguments(command_map, arg_error);
    if (result != 0) {
        LOG(ERROR) << "Mandatory argument: " << arg_error << " missing";
        LOG(INFO) << kUsagePublic;
        return -1;
    }

    result = command.checkMandatoryPosition(command_map, arg_error);
    if (result != 0) {
        LOG(ERROR) << "Mandatory argument " << arg_error
                   << " is not on its correct position ("
                   << command_map[arg_error].position << ").";
        LOG(INFO) << kUsagePublic;
        return -1;
    }

    std::string folder_path;    // Path to store the depth frames
    std::string json_file_path; // Get the .json file from command line

    uint32_t n_frames = 0;
    uint8_t mode = 0;
    std::string ip;

    google::InitGoogleLogging(argv[0]);
    FLAGS_alsologtostderr = 1;

    LOG(INFO) << "ADCAM version: " << aditof::getKitVersion()
              << " | SDK version: " << aditof::getApiVersion()
              << " | branch: " << aditof::getBranchVersion()
              << " | commit: " << aditof::getCommitVersion();

    Status status = Status::OK;
    // Parsing the arguments from command line
    json_file_path = std::string(command_map["-lcf"].value.c_str());

    // Parsing output folder
    folder_path = std::string(command_map["-f"].value.c_str());

    // Parsing frame rate
    uint16_t fps = std::stoi(command_map["-fps"].value);
    if (fps == 0 || fps > 60) {
        LOG(ERROR) << "Invalid frame rate: " << fps
                   << ". Valid range is 1 to 30 fps.";
        return -1;
    }

    // Parsing number of frames
    n_frames = std::stoi(command_map["-n"].value);

    if (!command_map["-m"].value.empty()) {
        mode = std::stoi(command_map["-m"].value);
    }

    // Parsing ip
    if (!command_map["-ip"].value.empty()) {
        ip = command_map["-ip"].value;
    }

    const bool fuse = !command_map["-fuse"].value.empty();
    ModeFusionConfig fusion;
    if (fuse) {
        if (!parseFusionMethod(command_map["-fusion-method"].value,
                               fusion.method)) {
            LOG(ERROR) << "Invalid --fusion-method value '"
                       << command_map["-fusion-method"].value
                       << "': expected srlr, lrinval or twolr";
            return -1;
        }
        const bool needPair =
            (fusion.method != ModeFusionMethod::LrInvalidation);
        if (!parseFuseModes(command_map["-fuse"].value, needPair,
                            fusion.firstMode, fusion.secondMode)) {
            LOG(ERROR) << "Invalid --fuse value '" << command_map["-fuse"].value
                       << "': expected "
                       << (needPair
                               ? "<firstMode>,<secondMode>, e.g. --fuse 0,7"
                               : "<mode>, e.g. --fuse 7");
            return -1;
        }
        if (!ip.empty()) {
            LOG(ERROR) << "Mode fusion is not supported with --ip";
            return -1;
        }
    }

    const bool lensScatter = !command_map["-lens-scatter"].value.empty();
    if (lensScatter && (fuse || !ip.empty())) {
        LOG(ERROR) << "--lens-scatter is not supported with --fuse or --ip";
        return -1;
    }

    //Parsing CCB path
    std::string ccbFilePath;
    if (!command_map["-ccb"].value.empty()) {
        ccbFilePath = command_map["-ccb"].value;
    }

    bool saveconfigurationFile = false;
    std::string saveconfigurationFileValue = command_map["-scf"].value;
    if (!saveconfigurationFileValue.empty()) {
        if (saveconfigurationFileValue.find(".json") == std::string::npos) {
            saveconfigurationFileValue += ".json";
        }
        saveconfigurationFile = true;
        json_file_path = "";
    }

    LOG(INFO) << "Output folder: " << folder_path;
    if (fuse) {
        LOG(INFO) << "Mode fusion (" << command_map["-fusion-method"].value
                  << "): " << command_map["-fuse"].value;
    } else {
        LOG(INFO) << "Mode: " << command_map["-m"].value
                  << (lensScatter ? " (lens scatter)" : "");
    }
    LOG(INFO) << "Number of frames: " << n_frames;
    LOG(INFO) << "Json file: " << json_file_path;

    if (!ip.empty()) {
        LOG(INFO) << "Ip address is: " << ip;
    }

    if (!ccbFilePath.empty()) {
        LOG(INFO) << "Path to store CCB content: " << ccbFilePath;
    }

    System system;
    std::vector<std::shared_ptr<Camera>> cameras;

    if (!ip.empty()) {
        ip = "ip:" + ip;
        system.getCameraList(cameras, ip);
    } else {
        system.getCameraList(cameras);
    }

    if (cameras.empty()) {
        LOG(WARNING) << "No cameras found";
        return -1;
    }

    auto camera = cameras.front();

    status = camera->initialize(json_file_path);
    if (status != Status::OK) {
        LOG(ERROR) << "Could not initialize camera!";
        return -1;
    }

    if (saveconfigurationFile) {
        status = camera->saveDepthParamsToJsonFile(saveconfigurationFileValue);
        if (status != Status::OK) {
            LOG(INFO) << "Could not save current configuration info to "
                      << saveconfigurationFileValue;
        } else {
            LOG(INFO) << "Current configuration info saved to file "
                      << saveconfigurationFileValue;
        }
    }

    aditof::CameraDetails cameraDetails;
    camera->getDetails(cameraDetails);

    // Get modes
    std::vector<uint8_t> availableModes;
    status = camera->getAvailableModes(availableModes);
    if (status != Status::OK || availableModes.empty()) {
        LOG(ERROR) << "Could not aquire modes";
        return -1;
    }

    std::shared_ptr<DepthSensorInterface> depthSensor = camera->getSensor();
    std::string sensorName;
    status = depthSensor->getName(sensorName);

    if (fuse) {
        if (fusion.method == ModeFusionMethod::LrInvalidation) {
            std::map<std::string, std::string> params = {
                {"lrInvalType", command_map["-lrinval-type"].value}};
            camera->setFrameProcessParams(params, fusion.firstMode);
        } else if (!isValidFusionPair(*camera, fusion)) {
            return -1;
        }
        status = camera->setModeFusion(fusion);
        if (status != Status::OK) {
            LOG(ERROR) << "Could not start mode fusion!";
            return -1;
        }
    } else {
        if (lensScatter &&
            camera->setLensScatterCompensation(true) != Status::OK) {
            LOG(ERROR) << "Could not enable lens scatter compensation!";
            return -1;
        }
        status = camera->setMode(mode);
        if (status != Status::OK) {
            LOG(ERROR) << "Could not set camera mode!";
            return -1;
        }
    }

    if (json_file_path.empty()) {
        status = camera->adsd3500SetFrameRate(fps);
        if (status != Status::OK) {
            LOG(ERROR) << "Could not set frame rate on camera!";
            return -1;
        }
    }

    // Get frame rate set to inform user
    status = camera->adsd3500GetFrameRate(fps);
    if (status != Status::OK) {
        LOG(ERROR) << "Could not get frame rate from camera!";
        return -1;
    }

    // Store CCB to file
    if (!ccbFilePath.empty()) {
        status = camera->saveModuleCCB(ccbFilePath);
        if (status != Status::OK) {
            LOG(INFO) << "Failed to store CCB to " << ccbFilePath;
        }
    }

    if (n_frames == 0) {
        LOG(INFO) << n_frames << " frames requested, exiting." << std::endl;
        return -1;
    }

    // Program the camera with cfg passed, set the mode by writing to 0x200 and start the camera
    status = camera->start();
    if (status != Status::OK) {
        LOG(ERROR) << "Could not start camera!";
        return -1;
    }

    aditof::Frame frame;
    FrameDetails fDetails;

    //drop first frame
    status = camera->requestFrame(&frame);
    if (status != Status::OK) {
        LOG(ERROR) << "Could not request frame!";
        return -1;
    }

    auto start_time = std::chrono::high_resolution_clock::now();

    // Fusion delivers one frame per SR/LR pair, i.e. at fps/2.
    const long long sensorFramesPerOutput = fuse ? 2 : 1;
    long long runtime_in_ms =
        (((long long)n_frames * 1000 * sensorFramesPerOutput) / (long long)fps);
    long long max_runtime_in_ms = 600000; // 10 minutes

    LOG(INFO) << "Starting capture of " << n_frames << " frames.";
    LOG(INFO) << "Expected capture time (ms): " << runtime_in_ms;
    LOG(INFO) << "Maximum allowed capture time (ms): " << max_runtime_in_ms;
    LOG(INFO) << "FPS: " << fps;
    if (fuse) {
        LOG(INFO) << "Fused output FPS: " << (double)fps / 2.0;
    }

    if (runtime_in_ms > max_runtime_in_ms) {
        runtime_in_ms = max_runtime_in_ms;

        LOG(WARNING) << "The requested number of frames will take more than 10 "
                        "minutes to capture. Limiting the capture time to 10 "
                        "minutes.";
    }

    long long milliseconds = 0;
    uint32_t frames_captured = 0;
    bool requestFailed = false;

    status = camera->startRecording(folder_path);
    if (status != Status::OK) {
        LOG(ERROR) << "Unable to start recording!";
        return -1;
    }

    while (frames_captured < n_frames) {
        auto end_time = std::chrono::high_resolution_clock::now();
        auto total_time_ms_duration =
            std::chrono::duration_cast<std::chrono::milliseconds>(end_time -
                                                                  start_time);
        milliseconds = total_time_ms_duration.count();
        if (milliseconds >= runtime_in_ms) {
            LOG(WARNING) << "Maximum capture time reached. Stopping capture.";
            break;
        }
        status = camera->requestFrame(&frame);
        if (status != Status::OK) {
            LOG(ERROR) << "Unable to request frame!";
            requestFailed = true;
            break;
        }
        frames_captured++;
        std::this_thread::sleep_for(
            std::chrono::milliseconds(5)); // Sleep for 5ms
    }

    LOG(INFO) << "Waiting for frames to be written...";
    uint32_t framesWritten = 0;
    framesWritten = camera->getRecordedFrameCount();
    int waitCount = 0;
    while (!requestFailed && framesWritten < n_frames && waitCount < 100) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        framesWritten = camera->getRecordedFrameCount();
        waitCount++;
    }

    LOG(INFO) << "Capture complete. Frames requested: " << frames_captured;
    status = camera->stopRecording();
    if (status != Status::OK) {
        LOG(WARNING) << "Unable to stop recording!";
    }

    if (milliseconds > 0.0 && frames_captured > 0) {
        double measured_fps =
            (double)frames_captured / ((double)milliseconds / 1000.0);
        LOG(INFO) << "Measured FPS: " << measured_fps;
    }

    status = camera->stop();
    if (status != Status::OK) {
        LOG(ERROR) << "Error stopping camera!";
        return -1;
    }
    return 0;
}
