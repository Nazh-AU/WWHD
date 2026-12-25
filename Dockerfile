FROM ubuntu:24.04

ARG DKP_HOST=apt.devkitpro.org
ARG DKP_SCRIPT=install-devkitpro-pacman
ARG OUNCE_HOST=pkg.ouncebrew.org
ARG OUNCE_KEY=DFEAE7FA965D1E6C0D41D4D75DB9FDBFA4A4DE29
ARG GH_HOST=github.com
ARG DRAKO_PATH=Nazh-AU/WWHD/releases/download/build-tools-1/drako3d-switch2-prebuilt.zip
ARG UAM2_PATH=ouncebrew/uam2.git

ENV DEBIAN_FRONTEND=noninteractive
ENV DEVKITPRO=/opt/devkitpro
ENV CARGO_HOME=/opt/cargo
ENV RUSTUP_HOME=/opt/rustup
ENV WINEDEBUG=-all
ENV NVIDIA_DRIVER_CAPABILITIES=all
ENV NVIDIA_VISIBLE_DEVICES=all
ENV PATH="/opt/devkitpro/tools/bin:/opt/devkitpro/devkitA64/bin:/opt/cargo/bin:${PATH}"

# 1. Enable universe & i386 multiarch before installing packages
RUN dpkg --add-architecture i386 \
    && apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates software-properties-common \
    && add-apt-repository universe -y \
    && rm -rf /var/lib/apt/lists/*

# 2. Install host build tools, Mesa/uam2 dependencies, & Wine + Vulkan for HD texture tooling (used by setup.sh)
RUN apt-get update && apt-get install -y --no-install-recommends \
    gnupg dirmngr wget curl git unzip rsync sudo \
    build-essential cmake make ninja-build meson pkg-config \
    python3 python3-pip python3-venv python3-mako python3-yaml python3-pil python3-pycryptodome python3-numpy \
    libclang-dev libdrm-dev zlib1g-dev libzstd-dev libelf-dev libexpat1-dev \
    bison flex glslang-tools spirv-tools \
    wine wine64 wine32:i386 mesa-vulkan-drivers libvulkan1 libegl1 libgl1 \
    && pip3 install --no-cache-dir --break-system-packages --upgrade "meson>=1.7.0" && rm -rf /var/lib/apt/lists/*
    

# 3. Install devkitpro-pacman, Switch toolchain, & ouncebrew Switch 2 SDK
RUN cd /tmp \
    && wget -U "dkp-apt" "https://${DKP_HOST}/${DKP_SCRIPT}" \
    && chmod +x "./${DKP_SCRIPT}" && sed -i "s/apt-get install/apt-get install -y/g" "./${DKP_SCRIPT}" \
    && "./${DKP_SCRIPT}" \
    && rm -f "./${DKP_SCRIPT}" \
    && curl -fsSL -o /tmp/ounce.gpg "https://${OUNCE_HOST}/ounce.gpg" \
    && /opt/devkitpro/pacman/bin/pacman-key --gpgdir /opt/devkitpro/pacman/etc/pacman.d/gnupg --add /tmp/ounce.gpg \
    && /opt/devkitpro/pacman/bin/pacman-key --gpgdir /opt/devkitpro/pacman/etc/pacman.d/gnupg --lsign-key "${OUNCE_KEY}" \
    && rm -f /tmp/ounce.gpg \
    && printf '\n[ounce]\nServer = https://%s\n' "${OUNCE_HOST}" >> /opt/devkitpro/pacman/etc/pacman.conf \
    && dkp-pacman -Syu --noconfirm \
    && dkp-pacman -S --needed --noconfirm \
       switch-dev switch-cmake switch-lz4 switch-zlib deko3d uam \
       libounce ouncevk libkaihen \
    && dkp-pacman -Scc --noconfirm

# 4. Install Rust >= 1.85.0, bindgen-cli, & cbindgen (isolated layer for build caching)
RUN curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y --no-modify-path \
    && cargo install cbindgen bindgen-cli \
    && rm -rf /opt/cargo/registry /opt/cargo/git

# 5. Pre-install drako3d & compile native Linux uam2 shader compiler
RUN cd /tmp \
    && curl -fsSL -o drako3d.zip "https://${GH_HOST}/${DRAKO_PATH}" \
    && unzip -q drako3d.zip -d /tmp/drako3d \
    && cp -r /tmp/drako3d/devkitPro/* /opt/devkitpro/ \
    && git clone --recursive "https://${GH_HOST}/${UAM2_PATH}" /tmp/uam2 \
    && meson setup /tmp/uam2/build /tmp/uam2 -Dbuildtype=debugoptimized \
    && ninja -C /tmp/uam2/build \
    && install -Dm 0755 /tmp/uam2/build/source/uam2 /opt/devkitpro/tools/bin/uam2 \
    && rm -rf /tmp/drako3d* /tmp/uam2

# Expects the WWHD repository bind-mounted to /work at runtime:
#   NVIDIA:    docker run --rm -it --gpus all -v "$PWD:/work" wwhd-builder [-NoHd]
#   AMD/Intel: docker run --rm -it --device /dev/dri -v "$PWD:/work" wwhd-builder [-NoHd]
WORKDIR /work
ENTRYPOINT ["bash", "./setup.sh"]