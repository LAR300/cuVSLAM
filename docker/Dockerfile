FROM nvidia/cuda:13.0.0-devel-ubuntu24.04

ENV PIP_BREAK_SYSTEM_PACKAGES=1
ENV DEBIAN_FRONTEND=noninteractive

# ── System dependencies + dev tools ──────────────────────────────────────────
RUN apt-get update \
    && apt-get install -y --no-install-recommends --allow-change-held-packages \
    -o Dpkg::Options::="--force-confdef" -o Dpkg::Options::="--force-confold" \
    build-essential \
    cmake \
    ccache \
    curl \
    gdb \
    git \
    htop \
    libgtk-3-dev \
    libxkbcommon-x11-0 \
    ninja-build \
    patch \
    python3-pip \
    python3-dev \
    python3-venv \
    unzip \
    vim \
    vulkan-tools \
    wget \
    zstd \
    pkg-config \
    libusb-1.0-0-dev \
    libssl-dev \
    libglfw3-dev \
    libgl1-mesa-dev \
    libglu1-mesa-dev \
    libatlas-base-dev \
    libsuitesparse-dev \
    libeigen3-dev \
    && apt-get clean \
    && rm -rf /var/lib/apt/lists/*

# ── ccache configuration ─────────────────────────────────────────────────────
ENV CCACHE_DIR=/cuvslam/.ccache
ENV CMAKE_C_COMPILER_LAUNCHER=ccache
ENV CMAKE_CXX_COMPILER_LAUNCHER=ccache
ENV CMAKE_CUDA_COMPILER_LAUNCHER=ccache

# ── Clone and build librealsense (v2.57.6 for Ubuntu 24.04) ──────────────────
RUN git clone --branch v2.57.6 --depth 1 https://github.com/realsenseai/librealsense.git /opt/librealsense \
    && cd /opt/librealsense \
    && mkdir build && cd build \
    && cmake ../ \
    -DCMAKE_BUILD_TYPE=Release \
    -DFORCE_RSUSB_BACKEND=ON \
    -DBUILD_EXAMPLES=true \
    -DBUILD_PYTHON_BINDINGS=true \
    -DPYTHON_EXECUTABLE=$(which python3) \
    && make -j$(nproc) \
    && make install

# Copy udev rules for RealSense cameras
RUN mkdir -p /etc/udev/rules.d/ && cp /opt/librealsense/config/99-realsense-libusb.rules /etc/udev/rules.d/

# Set Python path for pyrealsense2
ENV PYTHONPATH=/opt/librealsense/build/Release

# ── GUI dependencies for rerun-sdk ───────────────────────────────────────────
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
    -o Dpkg::Options::="--force-confdef" -o Dpkg::Options::="--force-confold" \
    libx11-6 \
    libxext6 \
    libxrender1 \
    libxtst6 \
    libxi6 \
    libgl1 \
    libglx-mesa0 \
    libglib2.0-0 \
    libsm6 \
    libxrandr2 \
    libxss1 \
    libxcb1 \
    libxcomposite1 \
    libxcursor1 \
    libxdamage1 \
    libxfixes3 \
    libxinerama1 \
    libnss3 \
    libcups2 \
    libdbus-1-3 \
    libatk1.0-0 \
    libgtk-3-0 \
    libgdk-pixbuf2.0-0 \
    libpangocairo-1.0-0 \
    libcairo2 \
    libpango-1.0-0 \
    libatspi2.0-0 \
    libdrm2 \
    libgbm1 \
    libasound2t64 \
    && apt-get clean \
    && rm -rf /var/lib/apt/lists/*

# ── Python packages (examples deps + rerun) ──────────────────────────────────
# Install early so they are cached; the wheel for cuvslam is built at dev time.
COPY examples/requirements.txt /tmp/requirements.txt
RUN pip3 install -r /tmp/requirements.txt --break-system-packages \
    && rm /tmp/requirements.txt

# ── Working directory (source is bind-mounted at runtime) ─────────────────────
WORKDIR /cuvslam

# Persistent build directory inside the container
ENV CUVSLAM_BUILD_DIR=/cuvslam/build

# ── Dev helper scripts ────────────────────────────────────────────────────────
# Usage inside the container:
#   dev-build          — incremental Release build (Ninja)
#   dev-build Debug    — incremental Debug build
#   dev-install-py     — rebuild & reinstall the PyCuVSLAM wheel
#   dev-test           — run CTest

RUN printf '#!/usr/bin/env bash\n\
    set -e\n\
    BUILD_TYPE="${1:-Release}"\n\
    cmake \\\n\
    -G Ninja \\\n\
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \\\n\
    -DCMAKE_C_COMPILER_LAUNCHER=ccache \\\n\
    -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \\\n\
    -DCMAKE_CUDA_COMPILER_LAUNCHER=ccache \\\n\
    -S /cuvslam -B "$CUVSLAM_BUILD_DIR"\n\
    cmake --build "$CUVSLAM_BUILD_DIR" -j "$(nproc)"\n\
    echo "Build ($BUILD_TYPE) complete."\n' > /usr/local/bin/dev-build \
    && chmod +x /usr/local/bin/dev-build

RUN printf '#!/usr/bin/env bash\n\
    set -e\n\
    dev-build "${1:-Release}"\n\
    pip3 install /cuvslam/python/ --break-system-packages --no-build-isolation\n\
    echo "PyCuVSLAM installed."\n' > /usr/local/bin/dev-install-py \
    && chmod +x /usr/local/bin/dev-install-py

RUN printf '#!/usr/bin/env bash\n\
    set -e\n\
    cd "$CUVSLAM_BUILD_DIR"\n\
    ctest --output-on-failure -j "$(nproc)" "$@"\n' > /usr/local/bin/dev-test \
    && chmod +x /usr/local/bin/dev-test

# Test that pyrealsense2 can be imported
RUN python3 -c "import pyrealsense2 as rs; print('pyrealsense2 imported successfully')"

CMD ["/bin/bash"]
