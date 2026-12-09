----
![Static Badge](https://img.shields.io/badge/Important-FFD700?style=flat-square) 

This page is in preparation for the release 1.0.0. See the ADCAM tag [v1.0.0](https://github.com/analogdevicesinc/ADCAM/tree/v1.0.0) for the latest release.

----

![License](https://img.shields.io/badge/platform%20arch-ARM64-blue.svg)

[![Platform: NVIDIA Jetson Orin Nano](https://img.shields.io/badge/Platform-NVIDIA%20Jetson%20Orin%20Nano-%2376B900?style=plastic&logo=nvidia&logoColor=white&logoWidth=14)](https://developer.nvidia.com/embedded/jetson-orin)
[![OS: NVIDIA JetPack 6.2.2](https://img.shields.io/badge/OS-NVIDIA%20Jetpack%206.2.1%20(Ubuntu%2022.04)-%2376B900?style=plastic&logo=nvidia&logoColor=white&logoWidth=14)](https://developer.nvidia.com/embedded/jetson-orin)

[![Platform: Raspberry Pi 5](https://img.shields.io/badge/Platform-Raspberry%20Pi%205-%23A01339?style=plastic&logo=raspberrypi&logoColor=white)](https://www.raspberrypi.com/)
[![OS: Raspberry Pi OS 64-bit](https://img.shields.io/static/v1?label=OS&message=Raspberry%20Pi%20OS%2064%2Dbit%202025%2D12%2D04&color=%23C51A4A&style=flat&logo=raspberrypi&logoColor=white)](https://www.raspberrypi.com/software/)

[![C++](https://img.shields.io/badge/Language-C%2B%2B-%2300599C?style=plastic&logo=cplusplus&logoColor=white)](https://isocpp.org)
[![Python](https://img.shields.io/badge/Language-Python-%233776AB?style=plastic&logo=python&logoColor=white)](https://www.python.org)

[![License](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE) 

# ADCAM Camera Kit

## Latest Release

* [ADCAM Release 1.0.0](https://github.com/analogdevicesinc/ADCAM/releases/tag/v1.0.0)
  * Please reference the **Quick Start Guide**, on the release page, for setting up the eval kit.
* [ADCAM Eval Kit Documentation](doc/user-guide/ADCAM-CameraKit-100.md)
* The [ADCAM GitHub Wiki](https://github.com/analogdevicesinc/ADCAM/wiki) is a jumping off point for other documentation.

```
ADCAM Installer v1.0.0
└─ ADCAM v1.0.0
   ├─ Dual ADSD3500 v8.1.0
   ├─ ToF-drivers v7.0.0
   └─ libaditof v7.1.0
      └─ Depth Compute Library 5.1.0
```

## Overview

This repository contains the source code for the ADI **ADCAM Camera Kit**, which is built around the **ADTF3175D Time-of-Flight (ToF) Mega-Pixel imager** and the **ADSD3500 Depth ISP**.  

The ADCAM hardware interfaces with the **NVIDIA Jetson Orin Nano Developer Kit** or the **Raspberry Pi 5** over **MIPI CSI-2** for image data, and uses **USB-C** solely for power. Unlike the earlier **ADTF3175D Evaluation Kit**, the ADCAM introduces two key improvements:

* **Dual ADSD3500 Depth ISPs**  
  Depth computation is fully handled by hardware, eliminating the need for proprietary SoC-based depth processing libraries. The only exception is the radial-to-XYZ (point cloud generation) step, which is implemented in the open-source [`libaditof`](https://github.com/analogdevicesinc/libaditof/tree/main) library.

This repository depends on the following components:

| Repo | Purpose |
|------|----------|
|[**ToF-drivers**](https://github.com/analogdevicesinc/ToF-drivers/tree/main)|Provides the V4L2 camera sensor driver for the ADSD3500 Depth ISP, along with device tree sources and kernel patches as required.|
|[**libaditof**](https://github.com/analogdevicesinc/libaditof/tree/main)|Provides the SDK supporting the ADCAM system, integrating ADSD3500 Depth ISP processing with the ADI ToF imager.|

## Supported Platforms

|Platform||
|--------|-----|
|[NVIDIA Jetson Orin Nano Developer Kit](https://www.nvidia.com/en-us/autonomous-machines/embedded-systems/jetson-orin/nano-super-developer-kit)|![ADCAM with Jetson Orin Nano Dev Kit](./doc/img/ADCAM-Jetson-Orin-Nano-Dev-Kit.png "ADCAM with Jetson Orin Nano Dev Kit")|
|[Raspberry Pi 5](https://www.raspberrypi.com/products/raspberry-pi-5/)|![ADCAM with the Raspberry Pi 5](./doc/img/ADCAM-Raspberry_Pi_5.png "ADCAM with the Raspberry Pi 5")|

### Requirements

* NVIDIA Jetson Orin Nano Developer Kit: JetPack 6.2.2
* Raspberry Pi 5: Raspberry Pi OS Full (64-bit) Debian Trixie, release 2025-12-04

## Examples

### Core Examples
| Example | Language | Description |
| --------- | ------------- | ----------- |
| tof-viewer | <a href="examples/tof-viewer"> C++ </a> | Graphical User interface for visualising stream from depth camera |
| data-collect | <a href="examples/data_collect"> C++ </a> | A command line application that takes in command line input arguments (like number of frames, mode to be set, folder location to save frame data) and captures the frames and stores in path provided |
| first-frame | <a href="examples/first-frame"> C++ </a> | A C++ that example that shows the steps required to get to the point where camera frames can be captured. |
| first-frame | <br> <a href="examples/bindings/python/first_frame"> Python </a> | A Python that example that shows the steps required to get to the point where camera frames can be captured. |
| streaming example | <br> <a href="examples/bindings/python/streaming"> Python </a> | A Python example that shows streaming depth frames. |

### Other Examples
| Example | Language | Description |
| --------- | ------------- | ----------- |
| ROS2 Application | <a href="https://github.com/analogdevicesinc/adi_3dtof_adtf31xx"> C++ </a> | A more extensive ROS2 example based on the ADI ToF SDK. |
| Stitching Algorithm | <a href="https://github.com/analogdevicesinc/adi_3dtof_image_stitching"> C++ </a> | A stiching algorithm using ADI ToF data. |

## Directory Structure
| Directory | Description |
| --------- | ----------- |
| apps | Applications specific to various targets and hosts. Currently contains the server applications for streaming to the host. |
| ci | Useful scripts for continuous integration |
| cmake | Helper files for cmake |
| dependencies | Contains third-party and owned libraries |
| doc | Documentation |
| examples | Example code for the supported programming languages |
| libaditof *(submodule)*| Submodule with SDK source code |
| scripts | Useful development scripts |
| sdcard-images-utils | Linux image build tools |
| tools | Standalone applications |
| ToF-drivers *(submodule)*| ADSD3500 V4L2 Camera Sensor device driver |

## Building the Eval Kit

Note, prior to committing to the repo it is important to format the source code, see the [code formatting](doc/code-formatting.md) document.

Steps below:
1. Installing the Pre-requisites
2. Cloning the Repo
3. Building and Installing the Kernel Pieces
4. Building the Eval Kit

Requirements:
* An internet connect is mandatory.

### 1. Installing the Pre-requisites

#### Pre-requisites
* CMake
* g++
* Python 3
* OpenCV - for the examples
* OpenGL - for the examples
* Doxygen - for documentation generation
* Graphviz - for documentation generation

#### Installing the pre-requisites

##### NVIDIA Jeston Orin Nano Dev Kit with JetPack 6.2.2
```console
sudo apt update
sudo apt install cmake g++ \
     libopencv-dev \
     libgl1-mesa-dev libglfw3-dev \
     doxygen graphviz \
     libxinerama-dev \
     libxcursor-dev \
     libxi-dev \
     libxrandr-dev \
     python3.10-dev
```

##### Raspberry Pi OS Full (64-bit) Debian Trixie, release 2025-12-04
```console
sudo apt update
sudo apt install cmake g++ \
     libopencv-dev \
     libgl1-mesa-dev libglfw3-dev \
     doxygen graphviz \
     libxinerama-dev \
     libxcursor-dev \
     libxi-dev \
     libxrandr-dev \
     python3.13-dev
```

#### Obtaining and Installing the Depth Compute Library

In addition the depth compute libraries are required. 

You can get the two libraries from the ADCAM release software, but please note in which case it is under an evaluation license.

For a non-eval license please contact us at *tof@analog.com*.

The two libraries files are:

* libtofi_compute.so
* libtofi_config.so

There are two options for pointing these libraries:

1. Set the **LIBTOFI_LIBDIR_PATH** enviroment variable to the path with these files.
2. Place the libraries must be in a folder called **libs** that in one level below the cloned ADCAM repo folder. For example:
```
(aditofpython_env) analog@analog-desktop:~/dev/ADCAM$ pwd
/home/analog/dev/ADCAM
(aditofpython_env) analog@analog-desktop:~/dev/ADCAM$ tree ../libs
../libs
├── libtofi_compute.so
├── libtofi_config.so
├── libtofi_ls_compute.so
└── libtofi_ls_config.so
```

Lens scatter compensation runs on CUDA (GPU) or NEON (CPU); **Auto** (default) uses CUDA on NVIDIA when available, else NEON.

* **CUDA**: its own build of the two libraries, **libtofi_ls_compute.so** and **libtofi_ls_config.so**. Place them in the same libraries folder (e.g. `../libs/`); they are installed next to libaditof. Needs a usable CUDA GPU.
* **NEON**: the ARM64 NEON build of **libtofi_compute.so** (ARM64-Rel5.3.0 or later). It loads the FFTW library **libfftw3f.so.3** at run time, so install it with `sudo apt install libfftw3-single3`, or put the libfftw3f.so.3 shipped with the library in a folder listed in **LD_LIBRARY_PATH** (a copy only next to libtofi_compute.so is not found).

Both libraries are loaded at run time and can be overridden with the **ADITOF_TOFI_LIBDIR** and **ADITOF_TOFI_LENS_SCATTER_LIBDIR** environment variables. Without either backend, lens scatter compensation is unavailable and the tof-viewer and pygame example do not offer it.

### 2. Cloning the Repo

```console
git clone https://github.com/analogdevicesinc/ADCAM.git
cd ADCAM
git submodule update --init
git checkout main
pushd libaditof
git checkout main
popd
pushd ToF-drivers
git checkout main
popd
```

### 3. Building and Installing the Kernel Pieces

Updating Linux with the ToF pieces is required before the eval kit is built. To build the kernel you will need a connection to the Internet.

If you are building on an SSD make sure the SSD has airflow since it is beneath the Jetson Orin Nano Dev Kit and may over heat as a result.

The example below using file name **NVIDIA_ToF_ADSD3500_REL_PATCH_08Apr26.zip** and path of **NVIDIA_ToF_ADSD3500_REL_PATCH_08Apr26**. Substitute with the **NVIDIA_ToF_ADSD3500_REL_PATCH_*** created by your build.

Note, this will take sometime to build.

#### NVIDIA Jetson Orin Nano Dev Kit with JetPack 6.2.2

##### Building & Installing

```
cd ADCAM/sdcard-images-utils/nvidia
./setup.sh
./runme.sh 7.1.0 main
unzip NVIDIA_ToF_ADSD3500_REL_PATCH_08Apr26.zip
cd NVIDIA_ToF_ADSD3500_REL_PATCH_08Apr26
sudo ./apply_patch.sh
sudo reboot
```

#### Raspberry Pi OS Full (64-bit) Debian Trixie, release 2025-12-04

##### Building & Installing

Note, this will take sometime to build.
```console
cd ADCAM/sdcard-images-utils/rpi
./setup.sh
./runme.sh 7.1.0 main
cd NVIDIA_ToF_ADSD3500_REL_PATCH_08Apr26
sudo ./apply_patch.sh
sudo reboot
```

### 4. Building the Eval Kit

#### Build

##### On Device Build: Jetson Orin Nano Dev Kit or Raspberry Pi 5
Let's start with a standard build. Where we need:
1. Clone the repo.
2. Update the required submodules.
3. Check out the requried branch.
4. Build the code.

```console
cd ADCAM/
mkdir build
cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
cmake --build . -j 6
```

##### CMake options

There are a number of build options available via the root CMakeLists.txt file:
```
option(WITH_EXAMPLES "Build examples?" ON)
option(WITH_DOC "Build documentation?" OFF)
option(WITH_PYTHON "Build python bindings?" ON)
option(WITH_NETWORK "Build network interface?" OFF)
option(WITH_OFFLINE "Build offline interface?" ON)
option(WITH_COMMAND_LINE_TOOLS "Build with command line tools?" ON)
option(WITH_GMSL "Camera connected over GMSL3 SerDes (NVIDIA only)?" OFF)
set(WITH_PLATFORM "AUTO" CACHE STRING "Platform selection") # Options: "AUTO", "NVIDIA", "RPI", "WSL2", or "HOST"
```

* **WITH_EXAMPLES**: Builds all examples that are in the _examples_ folder. Default: ON - ie, build examples.
* **WITH_DOC**: Builds the _doxygen_ documentation. Default: OFF - ie, do not build documentation.
* **WITH_PYTHON**: Builds the Python bindings library, which is required for the Python examples (see: examples/bindings/python). Default: ON - ie, build Python bindings.
* **WITH_NETWORK**: Builds ZMQ-based network interface (required for WSL2 networked setups). Default: OFF.
* **WITH_OFFLINE**: Builds offline replay interface for playing back recorded `.adcam` files. Default: ON.
* **WITH_COMMAND_LINE_TOOLS**: Builds command line tools. Default: ON.
* **WITH_GMSL**: For an NVIDIA Jetson whose ToF camera is connected over the MAX96723A/MAX96726A GMSL3 SerDes link. The SDK then resets the ADSD3500 through `TOFISP_RST_L` (`PP.01`) instead of `PAC.00` (the GMSL power enable on that board), and sets the ADSD3500 MIPI output to 1.5 Gbps with deskew disabled. With `WITH_RGB_CAMERA=ON` it also enables the ADSD3500 RGB FSYNC output (ADSD3500 firmware 8.3.0+) that triggers the slave-mode RGB ISP, reads the RGB ISP's embedded data (frame counters, exposure, gains) from each RGB frame, and skips reading the RGBD calibration, which this module does not have. With rotation enabled, ToF frames are rotated 90° counter-clockwise to match the module mounting, and RGB frames are rotated 180° by default (a loaded camera JSON's `rgbRotate180` overrides this). The GMSL link must already be brought up. Default: OFF.
* **WITH_PLATFORM**: Sets the target platform for the build. Default: AUTO - ie, attempt to auto detect the platform.
  * **AUTO**: Auto detect between NVIDIA, Raspberry Pi, or Host device
  * **NVIDIA**: Forces a build for NVIDIA Jetson Orin Nano Dev Kit
  * **RPI**: Forces a build for the Raspberry Pi 5
  * **WSL2**: Forces a build for Windows WSL2 (networked setup only; enables WITH_NETWORK automatically)
  * **HOST**: Forces a host-only build (no hardware target)

An example build showing how to change an option during the build process. For this we will disable building the Python bindings. 

Starting in the root of the cloned ADCAM folder:
```console
cd ADCAM
mkdir build
cd build
cmake -DWITH_PYTHON=OFF -DCMAKE_BUILD_TYPE=Release ..
cmake --build . -j 6
```
---
