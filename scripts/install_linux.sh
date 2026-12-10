#! /usr/bin/env bash
# Copyright 2015-2020 The Khronos Group Inc.
# SPDX-License-Identifier: Apache-2.0

# Install software in CI environment necessary to build on Linux.

# Exit if any command fails.
set -e

# Set parameters from command-line arguments, if any.
for i in $@; do
  eval $i
done

ARCH=${ARCH:-$(uname -m)}  # Architecture to install tools for.
FEATURE_DOC=${FEATURE_DOC:-ON}
FEATURE_GL_UPLOAD=${FEATURE_GL_UPLOAD:-ON}
FEATURE_VK_UPLOAD=${FEATURE_VK_UPLOAD:-ON}
FEATURE_LOADTESTS=${FEATURE_LOADTESTS:-OpenGL+Vulkan}
VULKAN_SDK_VER=${VULKAN_SDK_VER:-1.4.363.0}
VULKAN_INSTALL_DIR=${VULKAN_INSTALL_DIR:-~/VulkanSDK}
VULKAN_SDK=${VULKAN_SDK:-$VULKAN_INSTALL_DIR/$VULKAN_SDK_VER/$ARCH}

sudo apt-get -qq update

# Packages can be specified as 'package:architecture' pretty-much
# anywhere. Use :native to request a package for the build machine.
# See https://wiki.debian.org/Multiarch/HOWTO for information on
# multi-architecture package installs.

# Tools to run on the build host.
# LFS is not preinstalled in the arm64 image.
sudo apt-get -qq install git-lfs:native
sudo apt-get -qq install ninja-build:native
if [ "$FEATURE_DOC" = "ON" ]; then
  sudo apt-get -qq install doxygen:native
  sudo apt-get -qq install graphviz:native
fi
sudo apt-get -qq install rpm:native

if [ "$ARCH" = "$(uname -m)" ]; then
  dpkg_arch=native
  # gcc, g++ and binutils for native builds should already be installed
  # on CI platforms together with cmake.
  # sudo apt-get -qq install gcc g++ binutils make
else
  # Adjust for dpkg/apt architecture naming. How irritating that
  # it differs from what uname -m reports.
  if [ "$ARCH" = "x86_64" ]; then
    dpkg_arch=amd64
    gcc_pkg_arch=x86-64
  elif [ "$ARCH" = "aarch64" ]; then
    dpkg_arch=arm64
    gcc_pkg_arch=$ARCH
  fi
  sudo dpkg --add-architecture $dpkg_arch
  sudo apt-get update
  # Don't think this is right to install cross-compiler. apt reports
  # package not available.
  #sudo apt-get -qq install gcc:$dpkg_arch g++:$dpkg_arch binutils:$dpkg_arch
  # Try this where `arch` is x86-64 or arm64.
  sudo apt-get -qq install gcc-$gcc_pkg_arch-linux-gnu:native g++-$gcc_pkg_arch-linux-gnu:native binutils-$gcc_pkg_arch-linux-gnu:native
fi
if [[ "$SUPPORT_OPENCL" = "ON" ]]; then
  sudo apt-get -qq install pocl-opencl-icd:$dpkg_arch libpocl-dev:$dpkg_arch
  # This is still needed as only it provides libOpenCL.so.
  sudo apt-get -qq install ocl-icd-opencl-dev:$dpkg_arch
  # In case we need to check the OpenCL installation.
  #sudo apt-get -qq install clinfo:$dkpg_arch
  #clinfo
fi
if [[ "$FEATURE_GL_UPLOAD" = "ON" || "$FEATURE_LOADTESTS" =~ "OpenGL" ]]; then
  sudo apt-get -qq install libgl1:$dpkg_arch libgl1-mesa-dev:$dpkg_arch
fi
if [[ "$FEATURE_VK_UPLOAD" = "ON" || "$FEATURE_LOADTESTS" =~ "Vulkan" ]]; then
  sudo apt-get -qq install libvulkan1 libvulkan-dev:$dpkg_arch
fi

if [[ "$FEATURE_LOADTESTS" =~ "Vulkan" && !(-d $VULKAN_SDK) ]]; then
  # No Vulkan SDK for Linux/arm64 yet.
  if [[ "$dpkg_arch" != "amd64" ]]; then
    echo "No Vulkan SDK for Linux/$ARCH yet. Installing Vulkan components"
    echo "from Linux distribution."
    sudo apt-get -qq install libvulkan-dev:$dpkg_arch glslang-tools:$dpkg_arch glslc:$dpkg_arch vulkan-validationlayers:$dpkg_arch
    export VULKAN_SDK=""
  else
    echo "Download Vulkan SDK"
    vsdk_tar_file=vulkansdk-linux-$ARCH-$VULKAN_SDK_VER.tar.xz
    wget -P ~/Downloads https://vulkan.lunarg.com/sdk/download/$VULKAN_SDK_VER/linux/$vsdk_tar_file
    echo "Install Vulkan SDK"
    mkdir -p $VULKAN_INSTALL_DIR
    pushd $VULKAN_INSTALL_DIR
    tar xf ~/Downloads/$vsdk_tar_file
    popd
  fi
  # Needed by SDL3.
  sudo apt-get -qq install libx11-dev libxext-dev libxcursor-dev libxi-dev \
       libxfixes-dev libxrandr-dev libxrender-dev libxtst-dev libwayland-dev \
       libxkbcommon-dev libegl-dev libudev-dev
  # Needed by pthread-stubs speex && alsa. Don't know source of the first two
  # transitive dependencies. The third is from SDL3. Only pthread-stubs needs
  # autoconf-archive
  sudo apt-get -qq install autoconf autoconf-archive automake libtool
  # Needed by openssl. Don't know source of this transitive dependency.
  sudo apt-get -qq install linux-libc-dev
  # Needed by gettext. Don't know source of this transitive dependency.
  sudo apt-get -qq install bison
fi

if [[ (-n "$FEATURE_LOADTESTS" && "$FEATURE_LOADTESTS" != "OFF") || ("$FEATURE_TESTS" = "ON") ]]; then
  git lfs pull --include=tests/resources
fi

# vim:ai:ts=4:sts=2:sw=2:expandtab
