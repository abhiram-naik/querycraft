# ---- build stage ----
FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ cmake make \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt ./
COPY src ./src
COPY tools ./tools
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DQC_BUILD_TESTS=OFF \
    && cmake --build build -j"$(nproc)" --target querycraft_server querycraft

# ---- runtime stage ----
FROM ubuntu:24.04
RUN useradd --create-home --shell /usr/sbin/nologin app
WORKDIR /app
COPY --from=build /src/build/querycraft_server /src/build/querycraft /app/
COPY web ./web
USER app
ENV PORT=10000
EXPOSE 10000
CMD ["/app/querycraft_server", "--web", "/app/web"]
