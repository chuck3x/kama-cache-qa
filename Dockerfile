FROM ubuntu:22.04 AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY CMakeLists.txt ./
COPY include ./include
COPY src ./src
COPY bench ./bench

RUN cmake -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    && cmake --build build -j$(nproc)

FROM ubuntu:22.04 AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
    libstdc++6 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /src/build/cache_server /app/cache_server
COPY --from=builder /src/build/cache_bench /app/cache_bench

EXPOSE 8080
ENTRYPOINT ["/app/cache_server"]
CMD ["--host", "0.0.0.0", "--port", "8080", "--policy", "arc", "--capacity", "10000", "--shards", "8", "--threads", "4"]
