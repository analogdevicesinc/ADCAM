# NVIDIA Jetson Orin Nano — ADI ToF Kernel Build

This directory contains the host-side build system that produces the ADI ToF
ADSD3500 kernel/DTBO/module patch package for the **NVIDIA Jetson Orin Nano**
(JetPack 7.2.1, L4T 39.2.1).

---

## Directory contents

| Path | Description |
|------|-------------|
| `setup.sh` | Installs the host build dependencies (run once per build machine) |
| `runme.sh` | Downloads the NVIDIA BSP/kernel sources, applies the ADI patches, builds the kernel, and packages the result |
| `patches/` | `git am`-style patches applied on top of the NVIDIA BSP (`nv-public`, `kernel-noble`, `nvidia-oot`) plus the `ubuntu_overlay/` files bundled into the package |
| `scripts/system_upgrade/` | `apply_patch.sh` / `patch_validation.sh` — used **on the Jetson target** to install and validate the package produced by `runme.sh` (see its own [README](scripts/system_upgrade/README.md)) |
| `scripts/flash_jetson/`, `scripts/clone_sdcard/`, `scripts/clone_ssd/` | Additional target provisioning/cloning utilities (see each directory's own README) |
| `scripts/GMSL3_SerDe/` | GMSL3 serializer/deserializer (MAX96793/MAX96792) utilities |

---

## Requirements

- Build host: Ubuntu 24.04 (x86_64)
- ~50 GB free disk space
- Internet connection (downloads the NVIDIA toolchain and Jetson Linux BSP)
- `sudo` privileges (only needed for `setup.sh`)

---

## Step 1 — Install build dependencies

Run once per build machine:

```bash
cd /home/analog/Github/ADCAM/sdcard-images-utils/nvidia
./setup.sh
```

This installs the packages required to configure and cross-compile the
kernel: `bison flex python3-sphinx gcc-aarch64-linux-gnu libssl-dev
debootstrap zlib1g-dev device-tree-compiler bc g++ cmake libfftw3-dev
cuda-toolkit`.

`runme.sh` also checks for a smaller set of core tools (`git`, `make`, `gcc`,
`wget`, `tar`, `zip`, `bc`) at startup and will fail fast with instructions if
any are missing.

---

## Step 2 — Build the patch package

```bash
./runme.sh <sdk_version> <tof_branch_name>

# Example
./runme.sh 2.0.0 main
```

| Argument | Description |
|----------|--------------|
| `sdk_version` | SDK version string recorded in the generated `sw-versions` file (e.g. `2.0.0`) |
| `tof_branch_name` | Branch name recorded in `sw-versions` for traceability (e.g. `main`); informational only, it does not check out a branch |

The script is idempotent: the NVIDIA toolchain, BSP, and kernel sources are
only downloaded/synced once and reused on subsequent runs from `build/`.

### What it does

1. **check_dependencies** — verifies required host tools are installed
2. **init_environment** — creates `build/`, a dated patch output directory, and the build log under `build/logs/`
3. **configure_toolchain** — downloads and extracts the NVIDIA aarch64 cross-toolchain
4. **download_bsp_source** / **download_linux_kernel** — downloads the Jetson Linux `${L4T_VERSION}` BSP and runs `source_sync.sh` to fetch the kernel git trees
5. **apply_git_format_patches** — resets the `nv-public`, `kernel-noble`, and `nvidia-oot` component trees to the release tag and applies the patches in `patches/` with `git am`
6. **build_kernel_Image** — builds the kernel `Image`, out-of-tree modules, and device tree blobs/overlays
7. **copy_ubuntu_overlay** — bundles `patches/ubuntu_overlay/` into the package
8. **sw_version_info** — writes the `sw-versions` manifest
9. **create_package** — copies `apply_patch.sh`/`patch_validation.sh` into the package and zips it

### Output

A timestamped archive is created in this directory:

```
NVIDIA_ToF_ADSD3500_REL_PATCH_<DDMonYY>.zip
```

containing the kernel `Image`, device tree overlays, `kernel_supplements.tbz2`
(kernel modules), `sw-versions`, `ubuntu_overlay/`, `apply_patch.sh`, and
`patch_validation.sh`.

Build logs are kept under `build/logs/nvidia_build_<timestamp>.log`.

---

## Step 3 — Deploy the package on the Jetson

Copy the generated `.zip` to the Jetson Orin Nano and follow
[`scripts/system_upgrade/README.md`](scripts/system_upgrade/README.md) to run
`apply_patch.sh` and `patch_validation.sh` on the target.

---

## Exit codes (`runme.sh`)

| Code | Meaning |
|------|---------|
| `0` | Success |
| `1` | Invalid arguments |
| `2` | Dependency error |
| `3` | Download error |
| `4` | Build error |
| `5` | Archive error |

---

## Notes

- `runme.sh` sets `trap ... EXIT` to restore write permissions on `build/`
  before exiting (success, failure, or interruption), since the NVIDIA
  toolchain/BSP archives ship some files as read-only. This keeps
  `rm -rf build` working afterwards without `sudo`.
- Re-running `runme.sh` reuses the existing `build/` directory. To force a
  completely clean rebuild, remove it first: `rm -rf build`.
