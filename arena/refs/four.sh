#!/bin/sh
# Run from the repo root after building the images in refs/README.md and POSTGIS.md.
set -eu
vol=$(docker volume create)
pg=
cleanup() {
    if [ -n "$pg" ]; then docker rm -f "$pg" >/dev/null; fi
    docker volume rm "$vol" >/dev/null
}
trap cleanup EXIT
pg=$(docker run --rm -d --network none -v "$vol:/var/run/postgresql" -e POSTGRES_HOST_AUTH_METHOD=trust geotrie2-pgbench:16 -c listen_addresses=)
for i in $(seq 1 120); do
    if [ "$(docker exec "$pg" cat /proc/1/comm)" = postgres ]; then break; fi
    sleep .25
done
# Run all four clients in one container. Share only the local socket and client libraries.
docker exec "$pg" sh -ec '
    cd /var/run/postgresql
    mkdir client
    cp /usr/lib/postgresql/16/bin/psql client/
    ldd client/psql | awk "/=> \\// {print \$3}" | while read -r lib; do
        case "$lib" in */libc.so.*|*/libm.so.*|*/libresolv.so.*) continue;; esac
        cp -L "$lib" client/
    done'
COPYFILE_DISABLE=1 tar cf - -C arena/refs four.py nearest.cpp | docker run --rm -i --network none -v "$vol:/var/run/postgresql" gt2-refs sh -ec '
    tar xf -
    g++ -Wno-psabi -std=c++20 -O3 -mcpu=native nearest.cpp -o nearest -ls2 -labsl_raw_logging_internal -labsl_base -labsl_strings
    python3 four.py'
