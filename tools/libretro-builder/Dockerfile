FROM ubuntu@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

# Retry and time out stalled mirror downloads instead of hanging the CI job.
RUN printf 'Acquire::Retries "5";\nAcquire::http::Timeout "30";\nAcquire::https::Timeout "30";\n' \
    > /etc/apt/apt.conf.d/80-network

RUN apt-get update \
    && apt-get install -y --no-install-recommends build-essential cmake cc65 python3 \
    && rm -rf /var/lib/apt/lists/*
