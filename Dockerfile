FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends cmake g++ make
WORKDIR /src
COPY CMakeLists.txt .
COPY engine engine
COPY examples examples
RUN cmake -S . -B out -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF && cmake --build out --parallel 2

FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends python3 libstdc++6 && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY --from=build /src/out/stratadb_server /src/out/stratadb_replica /src/out/stratadb_remote /usr/local/bin/
COPY studio studio
COPY sdk/python/src sdk/python/src
COPY deploy/local.py .
RUN mkdir /data && chown 10001:10001 /data
USER 10001:10001
ENV PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
HEALTHCHECK --interval=15s --timeout=6s --start-period=15s CMD ["python3","local.py","health"]
CMD ["python3","local.py"]
