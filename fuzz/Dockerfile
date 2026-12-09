# The fuzzers of fuzz/targets.json, built with libFuzzer and AddressSanitizer, in one image; each runs as its own
# container (fuzz/run_target.sh <target>), started by fuzz/host/supervisor.py.
#
#   docker build -f fuzz/Dockerfile -t djinn-fuzz .
#   docker run --rm -v /tmp/http:/data djinn-fuzz http_request
ARG LLVM_VERSION=21

# libLLVM for the djinnc fuzzer and llvm-symbolizer for readable stack traces, in the build and in the image
FROM ubuntu:24.04 AS base
ARG LLVM_VERSION
ENV DEBIAN_FRONTEND=noninteractive
RUN for attempt in 1 2 3; do apt-get update && break || sleep 20; done \
    && apt-get install -y --no-install-recommends wget gnupg ca-certificates python3 \
    && wget -qO /etc/apt/trusted.gpg.d/apt.llvm.org.asc https://apt.llvm.org/llvm-snapshot.gpg.key \
    && echo "deb http://apt.llvm.org/noble/ llvm-toolchain-noble-${LLVM_VERSION} main" > /etc/apt/sources.list.d/llvm.list \
    && for attempt in 1 2 3; do apt-get update && break || sleep 20; done \
    && apt-get install -y --no-install-recommends libllvm${LLVM_VERSION} llvm-${LLVM_VERSION} \
    && rm -rf /var/lib/apt/lists/*
ENV ASAN_SYMBOLIZER_PATH=/usr/lib/llvm-${LLVM_VERSION}/bin/llvm-symbolizer

FROM base AS build
ARG LLVM_VERSION
# the djinnc that compiles djinnc from this checkout (any release new enough to build the current source)
ARG SEED_VERSION=v0.11.0
RUN for attempt in 1 2 3; do apt-get update && break || sleep 20; done \
    && apt-get install -y --no-install-recommends git build-essential zlib1g-dev libzstd-dev libxml2-dev libffi-dev \
        clang-${LLVM_VERSION} lld-${LLVM_VERSION} llvm-${LLVM_VERSION}-dev libclang-rt-${LLVM_VERSION}-dev \
    && rm -rf /var/lib/apt/lists/*
ENV PATH=/usr/lib/llvm-${LLVM_VERSION}/bin:$PATH
RUN mkdir -p /seed \
    && wget -qO- "https://github.com/IDjinn/djinn/releases/download/${SEED_VERSION}/djinn-${SEED_VERSION}-linux-x86_64.tar.gz" \
        | tar xz -C /seed --strip-components=1
WORKDIR /src
COPY . /src
ARG REVISION=unknown
RUN bash fuzz/build.sh /seed/bin/djinnc /out && echo "${REVISION}" > /out/revision

FROM base
COPY --from=build /out/bin /fuzz/bin
COPY --from=build /out/seeds /fuzz/seeds
COPY --from=build /out/dicts /fuzz/dicts
COPY --from=build /out/targets.json /out/revision /fuzz/
COPY --chmod=755 fuzz/run_target.sh /fuzz/run_target.sh
ARG REVISION=unknown
LABEL org.opencontainers.image.source="https://github.com/IDjinn/djinn" \
      org.opencontainers.image.revision="${REVISION}" \
      org.opencontainers.image.description="libFuzzer targets for djinnc, the std and the runtime"
VOLUME /data
ENTRYPOINT ["/fuzz/run_target.sh"]
