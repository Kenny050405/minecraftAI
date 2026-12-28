# Multi-stage C++20 Docker build for Render (and any container host)
FROM debian:bookworm-slim AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    pkg-config \
    libsqlite3-dev \
    nlohmann-json3-dev \
    libcurl4-openssl-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY CMakeLists.txt ./
COPY src/ ./src/
COPY tests/ ./tests/
COPY config/ ./config/
COPY data/ ./data/

RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j"$(nproc)" \
    && ctest --test-dir build --output-on-failure

FROM debian:bookworm-slim AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
    libsqlite3-0 \
    libcurl4 \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /src/build/minecraft_llm /app/minecraft_llm
COPY --from=builder /src/config /app/config
COPY --from=builder /src/data /app/data
RUN mkdir -p /app/data/shared_knowledge/private_users

ENV PORT=10000
EXPOSE 10000

CMD ["/app/minecraft_llm", "--config", "config", "--serve"]
