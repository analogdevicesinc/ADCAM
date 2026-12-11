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

#include <aditof/adsd3500_hardware_interface.h>
#include <aditof/camera.h>
#include <aditof/depth_sensor_interface.h>
#include <aditof/frame.h>
#include <aditof/log.h>
#include <aditof/system.h>
#include <aditof/version-kit.h>
#include <aditof/version.h>
#include <command_parser.h>
#include <fstream>
#include <ios>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

using namespace aditof;

static const char Help_Menu[] =
    R"(First-frame usage:
    first-frame
    first-frame (-h | --help)
    first-frame [-ip | --ip <ip>] [-m | --m <mode>] [-config | --config <config_file.json>]
    first-frame [-m | --m <mode>] [-lens-scatter | --lens-scatter] [-config | --config <config_file.json>]
    first-frame [-fuse | --fuse <firstMode>[,<secondMode>]] [-fusion-method | --fusion-method <srlr|lrinval|twolr>] [-lrinval-type | --lrinval-type <1-4>] [-config | --config <config_file.json>]

    Arguments:
      config_file.json   Input config_default.json file (which has *.ccb and *.cfg)

    Options:
      -h --help          Show this screen.
      -m --m <mode>      Mode to capture data in. [default: 0]
      -lens-scatter --lens-scatter
                         Lens scatter compensation (non-PCM mode).
                         Not with -fuse or -ip.
      -fuse --fuse <firstMode>[,<secondMode>]
                         Start mode fusion. Overrides -m.
                         Not supported with -ip.
      -fusion-method --fusion-method <srlr|lrinval|twolr>
                         srlr: one SR (0, 1, 3, 6) + one LR (7, 8) mode,
                               e.g. -fuse 0,7
                         lrinval: one SR or LR mode, e.g. -fuse 7
                         twolr: two LR modes (7, 8) of equal
                                resolution, e.g. -fuse 7,7
                         [default: srlr]
      -lrinval-type --lrinval-type <1-4>
                         lrinval criterion: 1 AB, 2 edge conf, 3 conf,
                         4 radial. [default: 1]

    NOTE: -m | --m argument supports both index and string (0/sr-native)

    Valid mode (-m | --m) options are:
        0: short-range native
        1: long-range native
        2: short-range Qnative
        3: long-range Qnative
        4: pcm-native
        5: long-range mixed
        6: short-range mixed

)";

/**
 * @brief Save a frame's data to a binary file
 * @param[in] frame The frame object containing the data to save
 * @param[in] frameType The type of frame data to save (e.g., "depth", "ab", "xyz")
 * @param[in] modeTag The mode tag for the output filename (e.g. "0" or "0_7")
 * @return Status indicating success or failure of the operation
 */
Status save_frame(aditof::Frame &frame, std::string frameType,
                  const std::string &modeTag) {

    uint16_t *data1;
    FrameDataDetails fDetails;
    Status status = Status::OK;

    bool frameHasType = frame.haveDataType(frameType);
    if (!frameHasType) {
        LOG(ERROR) << "Frame doesn't have data of type " + frameType + "!";
        return Status::INVALID_ARGUMENT;
    }

    status = frame.getData(frameType, &data1);
    if (status != Status::OK) {
        LOG(ERROR) << "Could not get frame data " + frameType + "!";
        return status;
    }

    if (!data1) {
        LOG(ERROR) << "no memory allocated in frame";
        return status;
    }

    std::ofstream g("out_" + frameType + "_" + fDetails.type + "mode_" +
                        modeTag + ".bin",
                    std::ios::binary);
    frame.getDataDetails(frameType, fDetails);
    g.write((char *)data1, fDetails.bytesCount);
    g.close();

    return status;
}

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
        {"-ip", {"--ip", false, "", "", true}},
        {"-m", {"--m", false, "", "0", true}},
        {"-fuse", {"--fuse", false, "", "", true}},
        {"-fusion-method", {"--fusion-method", false, "", "srlr", true}},
        {"-lrinval-type", {"--lrinval-type", false, "", "1", true}},
        {"-lens-scatter", {"--lens-scatter", false, "", "", false}},
        {"-config", {"--config", false, "last", "", false}}};

    CommandParser command;
    std::string arg_error;
    google::InitGoogleLogging(argv[0]);
    FLAGS_alsologtostderr = 1;

    // parse arguments
    command.parseArguments(argc, argv, command_map);
    int result = command.checkArgumentExist(command_map, arg_error);
    if (result != 0) {
        LOG(ERROR) << "Argument " << arg_error << " doesn't exist!";
        std::cout << Help_Menu;
        return -1;
    }

    result = command.helpMenu();
    if (result == 1) {
        std::cout << Help_Menu;
        return 0;
    } else if (result == -1) {
        LOG(ERROR) << "Usage of argument -h/--help"
                   << " is incorrect! Help argument should be used alone!";
        std::cout << Help_Menu;
        return -1;
    }

    result = command.checkValue(command_map, arg_error);
    if (result != 0) {
        LOG(ERROR) << "Argument: " << command_map[arg_error].long_option
                   << " doesn't have assigned or default value!";
        std::cout << Help_Menu;
        return -1;
    }

    result = command.checkMandatoryArguments(command_map, arg_error);
    if (result != 0) {
        LOG(ERROR) << "Mandatory argument missing";
        std::cout << Help_Menu;
        return -1;
    }

    LOG(INFO) << "ADCAM version: " << aditof::getKitVersion()
              << " | SDK version: " << aditof::getApiVersion()
              << " | branch: " << aditof::getBranchVersion()
              << " | commit: " << aditof::getCommitVersion();

    Status status = Status::OK;
    std::string configFile;
    std::string ip;
    uint8_t mode = 0;

    if (!command_map["-m"].value.empty()) {
        mode = std::stoi(command_map["-m"].value);
    }

    if (!command_map["-config"].value.empty()) {
        configFile = command_map["-config"].value;
    }

    if (!command_map["-ip"].value.empty()) {
        ip = "ip:" + command_map["-ip"].value;
    }

    const bool fuse = !command_map["-fuse"].value.empty();
    ModeFusionConfig fusion;
    if (fuse) {
        if (!parseFusionMethod(command_map["-fusion-method"].value,
                               fusion.method)) {
            LOG(ERROR) << "Invalid -fusion-method value '"
                       << command_map["-fusion-method"].value
                       << "': expected srlr, lrinval or twolr";
            return -1;
        }
        const bool needPair =
            (fusion.method != ModeFusionMethod::LrInvalidation);
        if (!parseFuseModes(command_map["-fuse"].value, needPair,
                            fusion.firstMode, fusion.secondMode)) {
            LOG(ERROR) << "Invalid -fuse value '" << command_map["-fuse"].value
                       << "': expected "
                       << (needPair ? "<firstMode>,<secondMode>, e.g. -fuse 0,7"
                                    : "<mode>, e.g. -fuse 7");
            return -1;
        }
        if (!ip.empty()) {
            LOG(ERROR) << "Mode fusion is not supported with -ip";
            return -1;
        }
    }

    const bool lensScatter = !command_map["-lens-scatter"].value.empty();
    if (lensScatter && (fuse || !ip.empty())) {
        LOG(ERROR) << "-lens-scatter is not supported with -fuse or -ip";
        return -1;
    }

    System system;

    std::vector<std::shared_ptr<Camera>> cameras;
    if (!ip.empty()) {
        status = system.getCameraList(cameras, ip);
    } else {
        status = system.getCameraList(cameras);
    }
    if (status != Status::OK || cameras.empty()) {
        LOG(WARNING) << "No cameras found";
        return 0;
    }

    auto camera = cameras.front();

    // Registering a callback to be executed when ADSD3500 issues an interrupt
    std::shared_ptr<DepthSensorInterface> sensor = camera->getSensor();
    aditof::SensorInterruptCallback callback = [](Adsd3500Status status) {
        LOG(INFO) << "Running the callback for which the status of ADSD3500 "
                     "has been "
                     "forwarded. ADSD3500 status = "
                  << status;
    };
    Status registerCbStatus = Status::UNAVAILABLE;
    auto adsd3500_hw =
        std::dynamic_pointer_cast<Adsd3500HardwareInterface>(sensor);
    if (adsd3500_hw) {
        registerCbStatus =
            adsd3500_hw->adsd3500_register_interrupt_callback(callback);
        if (registerCbStatus != Status::OK) {
            LOG(WARNING) << "Could not register callback";
        }
    } else {
        LOG(WARNING) << "ADSD3500 hardware interface not available (playback "
                        "mode or unsupported sensor)";
    }

    if (!configFile.empty()) {
        status = camera->initialize(configFile);
    } else {
        status = camera->initialize();
    }

    if (status != Status::OK) {
        LOG(ERROR) << "Could not initialize camera!";
        return 0;
    }

    aditof::CameraDetails cameraDetails;
    camera->getDetails(cameraDetails);

    std::vector<uint8_t> availableModes;
    camera->getAvailableModes(availableModes);
    if (availableModes.empty()) {
        std::cout << "no mode available!";
        return 0;
    }

    std::string modeTag = std::to_string(mode);
    if (fuse) {
        if (fusion.method == ModeFusionMethod::LrInvalidation) {
            std::map<std::string, std::string> params = {
                {"lrInvalType", command_map["-lrinval-type"].value}};
            camera->setFrameProcessParams(params, fusion.firstMode);
        } else if (!isValidFusionPair(*camera, fusion)) {
            return 0;
        }
        status = camera->setModeFusion(fusion);
        if (status != Status::OK) {
            LOG(ERROR) << "Could not start mode fusion!";
            return 0;
        }
        modeTag = std::to_string(fusion.firstMode);
        if (fusion.method != ModeFusionMethod::LrInvalidation) {
            modeTag += "_" + std::to_string(fusion.secondMode);
        }
    } else {
        if (lensScatter &&
            camera->setLensScatterCompensation(true) != Status::OK) {
            LOG(ERROR) << "Could not enable lens scatter compensation!";
            return 0;
        }
        status = camera->setMode(mode);
        if (status != Status::OK) {
            LOG(ERROR) << "Could not set camera mode!";
            return 0;
        }
    }

    status = camera->start();
    if (status != Status::OK) {
        LOG(ERROR) << "Could not start the camera!";
        return 0;
    }
    aditof::Frame frame;

    status = camera->requestFrame(&frame);
    if (status != Status::OK) {
        LOG(ERROR) << "Could not request frame!";
        camera->stop();
        return -1;
    } else {
        LOG(INFO) << "Successfully requested frame!";
    }

    save_frame(frame, "ab", modeTag);
    save_frame(frame, "depth", modeTag);
    save_frame(frame, "rgb", modeTag);

    status = camera->stop();
    if (status != Status::OK) {
        LOG(ERROR) << "Could not stop the camera!";
        return 0;
    }

    // Example of reading status of ADSD3500 chip and of imager
    int chipStatus, imagerStatus;
    status = camera->adsd3500GetStatus(chipStatus, imagerStatus);
    if (status != Status::OK) {
        LOG(ERROR) << "Could not get imager error codes!";
        return 0;
    }

    LOG(INFO) << "Chip status error code: " << chipStatus;
    LOG(INFO) << "Imager status error code: " << imagerStatus;

    Metadata metadata;
    status = frame.getMetadataStruct(metadata);
    if (status != Status::OK) {
        LOG(ERROR) << "Could not get frame metadata!";
        return 0;
    }

    LOG(INFO) << "Sensor Temperature: " << metadata.sensorTemperature;
    LOG(INFO) << "Laser Temperature: " << metadata.laserTemperature;
    LOG(INFO) << "Frame Number: " << metadata.frameNumber;
    LOG(INFO) << "Mode: " << static_cast<unsigned int>(metadata.imagerMode);

    // Example on how to unregister a callback from ADSD3500 interupts
    if (registerCbStatus == Status::OK && adsd3500_hw) {
        adsd3500_hw->adsd3500_unregister_interrupt_callback(callback);
    }

    return 0;
}
