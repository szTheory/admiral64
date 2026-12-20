FROM debian@sha256:918311b7b6c4c6f68b232ba516584925f6c78ad82b6fd534b98979df6438e483

# Retry and time out stalled mirror downloads instead of hanging the CI job.
RUN printf 'Acquire::Retries "5";\nAcquire::http::Timeout "30";\nAcquire::https::Timeout "30";\n' \
    > /etc/apt/apt.conf.d/80-network

# VICE 3.9 is in contrib, so enable that component. Install the pinned
# emulator plus exactly the compiler, Xvfb and Python packages the capture
# scripts use, then drop the apt lists to keep the image small.
RUN sed -i 's/^Components: main$/Components: main contrib/' /etc/apt/sources.list.d/debian.sources \
    && apt-get update \
    && apt-get install -y --no-install-recommends \
      vice=3.9+dfsg-1 \
      gcc \
      libc6-dev \
      cmake \
      make \
      xvfb \
      xauth \
      python3 \
      python3-pil \
    && rm -rf /var/lib/apt/lists/*
