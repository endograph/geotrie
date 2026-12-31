set -eu
cd "$(dirname "$0")/../.."
tar cf - arena/refs arena/bench.py arena/judge.py entries/hardware-opus/prepare entries/hardware-opus/src | docker build -t gt2-refs -f arena/refs/Dockerfile - >&2
docker run --rm --network none gt2-refs
