# Dependency SDK only: the MatterLeast checkout is mounted at build time.
ARG BASE_IMAGE=ci-toolkit-windows-cross-qt6:local
FROM ${BASE_IMAGE}
LABEL org.opencontainers.image.source="https://github.com/Ri0n/matterleast" \
      org.opencontainers.image.description="Offline MatterLeast Windows x64 MinGW build SDK"
RUN test -s "$WINDOWS_QT_TARGET/plugins/multimedia/ffmpegmediaplugin.dll" \
    && test -s "$WINDOWS_QT_TARGET/share/licenses/ffmpeg/COPYING.LGPLv2.1"
RUN apt-get update && apt-get install -y --no-install-recommends openssl \
    && rm -rf /var/lib/apt/lists/*
COPY pins.json /opt/matterleast-sdk/pins.json
COPY prepare-dependencies.sh build-dependencies.sh /opt/matterleast-sdk/
RUN bash /opt/matterleast-sdk/prepare-dependencies.sh \
    && bash /opt/matterleast-sdk/build-dependencies.sh
COPY build.sh dependency-pins.py /opt/matterleast-sdk/
ENV WINDOWS_SOURCE_DIR=/src WINDOWS_BUILD_DIR=/build HOME=/tmp CCACHE_DIR=/build/ccache CCACHE_COMPILERCHECK=content
WORKDIR /build
ENTRYPOINT ["bash", "/opt/matterleast-sdk/build.sh"]
