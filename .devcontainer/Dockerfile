FROM mcr.microsoft.com/devcontainers/base:ubuntu

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates \
        dbus-x11 \
        git \
        g++ \
        make \
        nasm \
        novnc \
        pkg-config \
        python3 \
        python3-pip \
        python3-venv \
        tigervnc-standalone-server \
        tigervnc-tools \
        verilator \
        xfce4 \
        xfce4-terminal \
        xterm \
        libsdl2-dev \
        libzstd-dev \
        zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*
