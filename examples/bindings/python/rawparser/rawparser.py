#
# MIT License
#
# Copyright (c) 2025 Analog Devices, Inc.
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#

import aditofpython as tof
import numpy as np
import sys
import os
import argparse
import cv2 as cv
import open3d as o3d
import struct
import re


# Jet sampled at full 8-bit precision: 1020 distinct colours (cv.COLORMAP_JET has 256).
_JET_T = np.linspace(0.0, 1.0, 4096)[:, None]
JET_LUT_RGB = (np.clip(1.5 - 4.0 * np.abs(_JET_T - [0.75, 0.5, 0.25]), 0.0, 1.0) * 255 + 0.5).astype(np.uint8)

def jet_rgb(norm):
    """Map values in [0, 1] to RGB uint8 using the 1020-colour jet (same as the pygame example)."""
    return JET_LUT_RGB.take((np.clip(norm, 0.0, 1.0) * 4095 + 0.5).astype(np.uint16), axis=0)

# ---- CONSTANTS ----
MEGA_PIXEL = 1024
QMEGA_PIXEL = [512, 640, 256, 320]
PNG_EXT = '.png'
PLY_EXT = '.ply'
METADATA_LENGTH = 128
RAW_PARSER_VERSION = "2.0.0"
DEFAULT_CONF_BYTES = 4
DEFAULT_AB_BYTES = 2
DEFAULT_XYZ_BYTES = 6
DEFAULT_DEPTH_BYTES = 2

def safe_join(*args):
    return os.path.join(*args)

def parse_frame_range(range_str):
    """
    Accepts range_str 'N' (just N), 'N-' (N to the last frame) or 'N-M'.
    Returns (start, end) inclusive; end is None for 'N-'.
    """

    match = re.fullmatch(r'(\d+)(-(\d*))?', range_str)
    if not match:
        raise ValueError(f"Invalid frame range: {range_str}")
    start = int(match.group(1))
    if match.group(2) is None:
        return start, start
    end = int(match.group(3)) if match.group(3) else None
    if end is not None and end < start:
        raise ValueError(f"Invalid frame range: {range_str} (end before start)")
    return start, end

def generate_metadata(metadata, directory, base_filename, index, width, height):
    meta_path = safe_join(directory, f'metadata_{base_filename}_{index}.txt')
    with open(meta_path, 'w') as outfile:
        outfile.writelines(f'Metadata for frame {index}:\n')
        # metadata.width/height is the sensor size before rotation, so use the frame's size
        outfile.writelines(f'frameWidth: {width}\n')
        outfile.writelines(f'frameHeight: {height}\n')
        outfile.writelines(f'outputconfig: {metadata.outputConfiguration}\n')
        outfile.writelines(f'depthPhaseBits: {metadata.bitsInDepth}\n')
        outfile.writelines(f'ABBits: {metadata.bitsInAb}\n')
        outfile.writelines(f'confidenceBits: {metadata.bitsInConfidence}\n')
        outfile.writelines(f'invalidPhaseValue: {metadata.invalidPhaseValue}\n')
        outfile.writelines(f'frequencyIndex: {metadata.frequencyIndex}\n')
        outfile.writelines(f'frameNumber: {metadata.frameNumber}\n')
        outfile.writelines(f'imagerMode: {metadata.imagerMode}\n')
        outfile.writelines(f'numberOfPhases: {metadata.numberOfPhases}\n')
        outfile.writelines(f'numberOfFrequencies: {metadata.numberOfFrequencies}\n')
        outfile.writelines(f'ElapsedTimeinFrac: {metadata.elapsedTimeFractionalValue}\n')
        outfile.writelines(f'ElapsedTimeinSec: {metadata.elapsedTimeSecondsValue}\n')
        outfile.writelines(f'sensorTemp: {metadata.sensorTemperature}\n')
        outfile.writelines(f'laserTemp: {metadata.laserTemperature}\n')

EQ_TRIM = 0.005  # ignore this fraction of valid pixels at each end (stray / flying pixels)
EQ_BLEND = 0.75  # 1 = fully equalised (most detail), 0 = linear (colour tracks distance)
MM_RANGE = np.arange(65536, dtype=np.float32)
EQ_NEIGHBOURS = 6  # of 8 neighbours that must be within 5 % depth for a pixel to count
EQ_GAP_MM = 1000  # far depths beyond an empty gap this wide ...
EQ_ISLAND = 0.10  # ... holding under this share of pixels are ignored (stray-light ghosts)

def consistent_depth(depth):
    """Valid depths (every 2nd pixel) that agree with most of their neighbours,
    so scattered ghost / flying pixels (common in long-range modes) don't set the range."""
    d = depth[::2, ::2].astype(np.float32)
    h, w = d.shape
    p = np.pad(d, 1)
    tol = 0.05 * d
    agree = np.zeros(d.shape, np.uint8)
    for dy in range(3):
        for dx in range(3):
            if dy != 1 or dx != 1:
                agree += np.abs(p[dy:dy + h, dx:dx + w] - d) <= tol
    keep = (d > 0) & (agree >= EQ_NEIGHBOURS)
    if not keep.any():
        keep = d > 0
    return d[keep].astype(np.uint16)

def far_island_start(hist, total):
    """First depth (mm) of a small far cluster cut off from the scene by an empty gap, else 65536."""
    coarse = np.add.reduceat(hist, np.arange(0, 65536, 100))  # 100 mm bins
    n = EQ_GAP_MM // 100
    gap = np.convolve(coarse < 1e-4 * total, np.ones(n), "valid") == n
    beyond = total - np.cumsum(coarse)
    start = int(np.searchsorted(np.cumsum(hist), 0.5 * total)) // 100
    cand = np.flatnonzero((gap & (beyond[n - 1:] < EQ_ISLAND * total))[start:])
    return (start + cand[0]) * 100 if cand.size else 65536

def equalize_cdf(depth):
    """Auto colour scale: clip-limited histogram equalisation of valid depth.

    Returns a 65536-entry table mapping depth (mm) to its colour position in
    [0, 1], or None if no pixel is valid. Colours go where the pixels are, but no
    single mm value may take more than 1/256 of them, so a large flat surface
    (e.g. a wall) can't swallow the colormap. The outer EQ_TRIM of pixels at each
    end are clamped, and the result is blended with a linear scale (EQ_BLEND).
    """
    hist = np.bincount(consistent_depth(depth), minlength=65536).astype(np.float32)
    hist[0] = 0  # invalid depth
    total = hist.sum()
    if total == 0:
        return None
    hist[far_island_start(hist, total):] = 0
    total = hist.sum()
    cum = np.cumsum(hist)
    lo = int(np.searchsorted(cum, EQ_TRIM * total))
    hi = int(np.searchsorted(cum, (1 - EQ_TRIM) * total))
    hist[:lo] = 0
    hist[hi + 1:] = 0
    np.minimum(hist, max(1.0, hist.sum() / 256), out=hist)
    eq = np.cumsum(hist)
    eq /= eq[-1]
    lin = np.clip((MM_RANGE - lo) / max(hi - lo, 1), 0.0, 1.0)
    cdf = EQ_BLEND * eq + (1 - EQ_BLEND) * lin
    cdf[0] = 0.0
    return cdf

def cdf_ticks(cdf):
    """(colour position, mm) colorbar labels for an equalised scale."""
    return [(f, float(np.searchsorted(cdf, max(f, 1e-6)))) for f in (1.0, 0.75, 0.5, 0.25, 0.0)]

def colorize_depth(depth, dmin, dmax):
    """Map [dmin, dmax] mm across the jet colormap; invalid (0) pixels are black."""
    if dmax <= dmin:
        dmax = dmin + 1
    norm = np.clip((depth.astype(np.float32) - dmin) / (dmax - dmin), 0.0, 1.0)
    rgb = jet_rgb(norm)
    rgb[depth == 0] = 0
    return rgb

def depth_colorbar(height, ticks):
    """RGB panel with a vertical jet colorbar labelled in mm.

    ticks: (colour position, mm) pairs; position 0 = bottom of the bar, 1 = top.
    """
    panel_w, bar_x, bar_w, top = 90, 12, 16, 24
    bar_h = max(20, height - 40)
    panel = np.zeros((height, panel_w, 3), dtype=np.uint8)
    fr = np.linspace(1.0, 0.0, bar_h, dtype=np.float32)
    panel[top:top + bar_h, bar_x:bar_x + bar_w] = jet_rgb(fr)[:, None, :]
    color = (220, 220, 220)
    cv.rectangle(panel, (bar_x, top), (bar_x + bar_w - 1, top + bar_h - 1), color, 1)
    cv.putText(panel, "mm", (bar_x - 2, top - 8), cv.FONT_HERSHEY_SIMPLEX, 0.4,
               color, 1, cv.LINE_AA)
    for frac, val in ticks:
        ty = int(top + (1.0 - frac) * (bar_h - 1))
        cv.putText(panel, str(int(val)), (bar_x + bar_w + 4, ty + 4),
                   cv.FONT_HERSHEY_SIMPLEX, 0.4, color, 1, cv.LINE_AA)
    return panel

def generate_depth(depth_data, directory, base_filename, index, depth_range=None):
    """depth_range=(MIN, MAX) mm gives a fixed linear scale; None equalises this frame."""
    depth_frame = np.reshape(depth_data, (depth_data.shape[0], depth_data.shape[1]))
    cdf = None if depth_range else equalize_cdf(depth_frame)
    if cdf is not None:
        color_depth = jet_rgb(cdf.take(depth_frame.astype(np.uint16, copy=False)))
        color_depth[depth_frame == 0] = 0  # black, not the nearest-depth colour
        ticks = cdf_ticks(cdf)
    else:
        dmin, dmax = depth_range if depth_range else (0, 1)
        color_depth = colorize_depth(depth_frame, dmin, dmax)
        ticks = [(1.0, dmax), (0.5, (dmin + dmax) / 2), (0.0, dmin)]
    image = np.ascontiguousarray(
        np.hstack([color_depth, depth_colorbar(color_depth.shape[0], ticks)]))
    img = o3d.geometry.Image(image)
    o3d.io.write_image(safe_join(directory, f'depth_{base_filename}_{index}{PNG_EXT}'), img)

def generate_ab(ab_frame, directory, base_filename, index, log_image = False):
    norm_ab = cv.normalize(ab_frame, None, 0, 255, cv.NORM_MINMAX, dtype=cv.CV_8U)
    if log_image:
        c = 255 / np.log(1 + np.max(norm_ab))
        norm_ab = c * (np.log(norm_ab + 1))
        norm_ab = np.array(norm_ab, dtype=np.uint8)
    else:
        norm_ab = np.uint8(norm_ab)
    norm_ab = cv.cvtColor(norm_ab, cv.COLOR_GRAY2RGB)
    img = o3d.geometry.Image(norm_ab)
    o3d.io.write_image(safe_join(directory, f'ab_{base_filename}_{index}{PNG_EXT}'), img)

def generate_confidence(conf_frame, directory, base_filename, index):
    norm_conf = cv.normalize(conf_frame, None, 0, 255, cv.NORM_MINMAX, dtype=cv.CV_8U)
    norm_conf = 255 - np.uint8(norm_conf)
    img = o3d.geometry.Image(norm_conf)
    o3d.io.write_image(safe_join(directory, f'conf_{base_filename}_{index}{PNG_EXT}'), img)

def generate_rgb(rgb_data, directory, base_filename, index, width, height):
    """Generate RGB JPG from the BGR data returned by the SDK"""
    try:
        # SDK returns BGR format (3 bytes per pixel)
        if isinstance(rgb_data, np.ndarray):
            if rgb_data.ndim == 3 and rgb_data.shape == (height, width, 3):
                bgr_image = rgb_data
            elif rgb_data.ndim == 2 and rgb_data.shape == (height, width):
                bgr_image = cv.cvtColor(rgb_data, cv.COLOR_GRAY2BGR)
            else:
                bgr_image = rgb_data.reshape((height, width, 3))
        else:
            bgr_image = np.array(rgb_data, dtype=np.uint8, copy=False)
            bgr_image = bgr_image.reshape((height, width, 3))
        # Save as JPG (OpenCV handles BGR natively)
        output_path = safe_join(directory, f'rgb_{base_filename}_{index}.jpg')
        cv.imwrite(output_path, bgr_image, [cv.IMWRITE_JPEG_QUALITY, 95])
    except Exception as e:
        print(f"\nWarning: Failed to generate RGB frame {index}: {e}")

def generate_pcloud(xyz_frame, directory, base_filename, index, height, width, xyz_color=None):
    # Reinterpret uint16 storage as signed int16 (XYZ values are signed mm)
    # then convert to float64 required by o3d.utility.Vector3dVector
    xyz_frame = xyz_frame.astype(np.int16).reshape(-1, 3).astype(np.float64)
    # Apply Y/Z flip (equivalent to transform [[1,0,0,0],[0,-1,0,0],[0,0,-1,0],[0,0,0,1]])
    # using numpy directly — pc.transform() is broken in open3d 0.18.0
    xyz_frame[:, 1] *= -1
    xyz_frame[:, 2] *= -1
    point_cloud = o3d.geometry.PointCloud()
    point_cloud.points = o3d.utility.Vector3dVector(xyz_frame)
    if xyz_color is not None:
        rgba = np.asarray(xyz_color, dtype=np.uint8).reshape(-1, 4)
        # Grey where the point has no colour, black where the RGB camera
        # cannot see it (A is the XYZColorStatus), as in the ToF viewer
        colors = np.full((rgba.shape[0], 3), 0.5)
        valid = np.isin(rgba[:, 3], (int(tof.XYZColorStatus.Valid),
                                     int(tof.XYZColorStatus.Occluded)))
        colors[valid] = rgba[valid, :3] / 255.0
        point_cloud.colors = o3d.utility.Vector3dVector(colors)
    o3d.io.write_point_cloud(safe_join(directory, f'pointcloud_{base_filename}_{index}{PLY_EXT}'), point_cloud)

def generate_vid(main_dir, base_filename, processed_frames, width, height):
    vid_dir = safe_join(main_dir, f'vid_{base_filename}')
    make_dir(vid_dir)
    video_path = safe_join(vid_dir, f'vid_{base_filename}.mp4')
    video = cv.VideoWriter(video_path, cv.VideoWriter_fourcc(*"mp4v"), 10, (width * 2, height))
    for i in processed_frames:
        frame_dir = safe_join(main_dir, f"{base_filename}_{i}")
        depth_img = cv.imread(safe_join(frame_dir, f'depth_{base_filename}_{i}{PNG_EXT}'))
        ab_img = cv.imread(safe_join(frame_dir, f'ab_{base_filename}_{i}{PNG_EXT}'))
        if depth_img is None or ab_img is None:
            continue
        new_img = cv.hconcat([depth_img, ab_img])
        new_img = cv.resize(new_img, (width * 2, height))
        video.write(new_img)
    video.release()

def main():
    parser = argparse.ArgumentParser(
        description='Script to parse a raw file and extract different frame data')
    parser.add_argument("filename", type=str, help="bin filename to parse")
    parser.add_argument("-o", "--outdir", type=str, default=None, help="Output directory (optional)")
    parser.add_argument("-f", "--frames", type=str, default=None,
                        help="Frame range: N (just N), N- (from N to end), N-M (N to M inclusive)")
    parser.add_argument("-r", "--range", type=int, nargs=2, metavar=("MIN", "MAX"),
                        default=None,
                        help="Fixed linear depth color range in mm (default: auto, histogram-"
                             "equalised per frame so fine detail is visible)")
    args = parser.parse_args()

    if not os.path.exists(args.filename):
        sys.exit(f"Error: {args.filename} does not exist")

    base_filename, _ = os.path.splitext(os.path.basename(args.filename))
    if args.outdir:
        dir_path = os.path.abspath(args.outdir)
    else:
        base_dir, _ = os.path.splitext(args.filename)
        dir_path = base_dir

    print(f"rawparser {RAW_PARSER_VERSION}\nfilename: {args.filename}")

    system = tof.System()

    print("SDK version: ", tof.getApiVersion(), " | branch: ", tof.getBranchVersion(), " | commit: ", tof.getCommitVersion())

    # --- Parse frame range argument ---
    start_frame, end_frame = 0, sys.maxsize
    if args.frames:
        try:
            start_frame, end_frame = parse_frame_range(args.frames)
            if end_frame is None:
                end_frame = sys.maxsize
        except Exception as e:
            sys.exit(f"Invalid --frames argument: {e}")

    if args.range:
        if args.range[0] < 0 or args.range[1] <= args.range[0]:
            sys.exit(f"Invalid --range {args.range[0]} {args.range[1]}: need 0 <= MIN < MAX")
        print(f"Depth color range: {args.range[0]}-{args.range[1]} mm")
    else:
        print("Depth colours: auto (histogram-equalised per frame)")

    cameras = []
    status = system.getCameraList(cameras, "offline:")
    print("system.getCameraList()", status)

    camera1 = cameras[0]

    sensor = camera1.getSensor()
    
    status = camera1.initialize()
    if (status != tof.Status.Ok):
        sys.exit(f"Error: camera1.initialize() failed with status {status}")

    if not os.path.exists(dir_path):
        os.makedirs(dir_path)

    status = camera1.setPlaybackFile(args.filename)
    status = camera1.setMode(0)
    status = camera1.start()

    status = tof.Status.Ok
    
    frame_idx = start_frame
    while (status == tof.Status.Ok):
        print(f"\rProcessing Frame: {frame_idx}", end='', flush=True)
        frame = tof.Frame()
        status = camera1.requestFrame(frame, frame_idx)
        if (status != tof.Status.Ok):
            print("No more frames to read from file.")
            break

        frameDataDetails = tof.FrameDataDetails()
        status = frame.getDataDetails("depth", frameDataDetails)

        height = frameDataDetails.height
        width = frameDataDetails.width

        # Process Metadata
        metadata = tof.Metadata
        status, metadata = frame.getMetadataStruct()
        if (status != tof.Status.Ok):
            print("Cannot read metadata from frame.")
            break


        frame_dir = safe_join(dir_path, f"{base_filename}_{frame_idx}")
        if not os.path.exists(frame_dir):
            os.makedirs(frame_dir)
    
        # Get frame details to check which data types are available
        frameDetails = tof.FrameDetails()
        status = frame.getDetails(frameDetails)

        str_frame_idx = str(frame_idx).zfill(6)
        generate_metadata(metadata, frame_dir, base_filename, str_frame_idx,
                          frameDetails.width, frameDetails.height)

        # Build a list of available frame types
        available_types = [detail.type for detail in frameDetails.dataDetails]

        # Get the depth frame
        if "depth" in available_types:
            image_depth = np.asarray(frame.getData("depth"))
            generate_depth(image_depth, frame_dir, base_filename, str_frame_idx, args.range)

        # Get the AB frame
        if "ab" in available_types:
            image_ab = np.asarray(frame.getData("ab"))
            generate_ab(image_ab, frame_dir, base_filename, str_frame_idx, log_image = False)

        # Get the confidence frame
        if "conf" in available_types:
            image_conf = np.asarray(frame.getData("conf"))
            image_conf2 = image_conf.flatten()
            count = 0
            final_conf = np.zeros(frameDataDetails.width*frameDataDetails.height*4)
            for i in range(frameDataDetails.width*(frameDataDetails.height // 2)):
                packed_float = struct.pack('f', image_conf2[i])
            # Unpack the bytes into four uint8 values
                uint8_values = struct.unpack('2H', packed_float)
                array_data = np.array(uint8_values)
                for j in range(2):
                    final_conf[count+j] = array_data[j]
                    #print(j)
                count = count + 2
            image_conf = np.reshape(final_conf[frameDataDetails.width*frameDataDetails.height*0:frameDataDetails.width*frameDataDetails.height*1], \
                                    [frameDataDetails.height,frameDataDetails.width])
            generate_confidence(image_conf, frame_dir, base_filename, str_frame_idx)

        # Get the RGB frame
        if "rgb" in available_types:
            try:
                rgb_details = tof.FrameDataDetails()
                status_rgb = frame.getDataDetails("rgb", rgb_details)
                if (status_rgb == tof.Status.Ok and rgb_details.width > 0 and
                        rgb_details.height > 0):
                    rgb_data = frame.getData("rgb")
                    rgb_arr = np.array(rgb_data, copy=False)
                    try:
                        generate_rgb(
                            rgb_arr, frame_dir, base_filename, str_frame_idx,
                            rgb_details.width, rgb_details.height
                        )
                        print(f"    Saved RGB JPG")
                    except Exception as inner_e:
                        print(f"    Could not extract RGB: {inner_e}")
                else:
                    print(f"  - No RGB metadata in frame")
            except Exception as e:
                print(f"  Error processing RGB: {e}")

        # Get the point cloud, coloured from xyz_color when the recording has RGB
        if "xyz" in available_types:
            image_xyz = np.asarray(frame.getData("xyz"))
            xyz_color = None
            if "xyz_color" in available_types:
                xyz_color = np.asarray(frame.getData("xyz_color"))
            generate_pcloud(image_xyz, frame_dir, base_filename, str_frame_idx, height, width, xyz_color)

        frame_idx += 1
        if frame_idx > end_frame:
            break

    frame_idx = frame_idx - 1  # Adjust for last increment
    print(f"\nProcessed frames.")

    camera1.stop()

if __name__ == "__main__":
    main()
