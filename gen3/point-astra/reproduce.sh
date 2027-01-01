#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p tmp
export TMPDIR="$PWD/tmp/"
# BSD mktemp -d may use the system temp directory without a template.
cat > tmp/mktemp <<'END'
#!/bin/sh
exec /usr/bin/mktemp "$@" "${TMPDIR}trial.XXXXXXXX"
END
chmod +x tmp/mktemp
export PATH="$PWD/tmp:$PATH"
cd ../..
ATLAS_STATS=1 sh arena/gen3/run.sh point-astra "${1:-100000}" "${2:-42}"
