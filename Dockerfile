# Build stage: compile and run the unit tests, so a broken build never becomes an image.
FROM ubuntu:24.04 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends g++ cmake ninja-build libgtest-dev \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
 && cmake --build build \
 && ctest --test-dir build --output-on-failure

# Final stage: only the program and the C++ runtime library.
FROM ubuntu:24.04
RUN apt-get update \
 && apt-get install -y --no-install-recommends libstdc++6 \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --create-home fde
COPY --from=build /src/build/fde /usr/local/bin/fde
USER fde
WORKDIR /data
ENTRYPOINT ["fde"]
CMD ["help"]
