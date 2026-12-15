FROM ubuntu@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

# Retry and time out stalled mirror downloads instead of hanging the CI job.
RUN printf 'Acquire::Retries "5";\nAcquire::http::Timeout "30";\nAcquire::https::Timeout "30";\n' \
    > /etc/apt/apt.conf.d/80-network

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential ca-certificates cmake curl libasound2t64 libegl1 libgl1-mesa-dri \
    libpulse0 python3-pil retroarch=1.18.0+dfsg-1 squashfs-tools xauth xdotool xvfb \
    && rm -rf /var/lib/apt/lists/*

# Extract the verified AppImage without running its static loader under macOS emulation.
RUN curl --fail --location --silent --show-error --retry 2 \
    https://packages.es-de.org/release/3.5.0/ES-DE_x64.AppImage -o /tmp/es-de \
    && echo 'abc2999a12385f85775bd3f986fa891c76b69df3791f7c12e4c783cf3c3630f5  /tmp/es-de' | sha256sum -c - \
    && unsquashfs -processors 1 -offset 1226208 -dest /opt/squashfs-root /tmp/es-de \
    && rm /tmp/es-de
