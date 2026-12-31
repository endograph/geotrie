FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends g++ libs2-dev libabsl-dev libnanoflann-dev redis-server python3 python3-redis openjdk-21-jdk-headless ca-certificates curl
WORKDIR /lab
RUN curl -fsSL https://repo.maven.apache.org/maven2/org/apache/lucene/lucene-core/10.3.1/lucene-core-10.3.1.jar -o /lucene.jar && echo 'cf6b6283e0f9bd92f9e4d49aa73afb70dbd07742f453a95a964d745c6b5b245f  /lucene.jar' | sha256sum -c -
COPY arena/refs/*.cpp arena/refs/*.java arena/refs/build.sh ./
COPY entries/hardware-opus/prepare hardware/
COPY entries/hardware-opus/src hardware/src
RUN sh build.sh
COPY arena/bench.py arena/judge.py arena/refs/*.py ./
CMD ["python3","compare.py"]
