# Sourced by build.sh with JDK 17.
deps="$HOME/.cache/orbnet-android"
mkdir -p "$deps"
fetch() {
    if [[ ! -f "$deps/$1" ]]; then
        curl -fsSL --retry 3 --retry-all-errors --max-time 300 "$2" -o "$deps/$1.part"
        mv "$deps/$1.part" "$deps/$1"
    fi
    echo "$3  $deps/$1" | sha256sum -c -
}
fetch ftp.jar https://repo.maven.apache.org/maven2/commons-net/commons-net/3.11.1/commons-net-3.11.1.jar 3bb861274992dba5487de328303745b7085de72694b63a3300be1e057144311e

fetch okhttp.jar https://repo.maven.apache.org/maven2/com/squareup/okhttp3/okhttp/3.14.9/okhttp-3.14.9.jar 2570fab55515cbf881d7a4ceef49fc515490bc027057e666776a2832465aeca0
fetch okio.jar https://repo.maven.apache.org/maven2/com/squareup/okio/okio/1.17.2/okio-1.17.2.jar f80ce42d2ffac47ad4c47e1d6f980d604d247ceb1a886705cf4581ab0c9fe2b8

fetch web.aar https://dl.google.com/dl/android/maven2/androidx/webkit/webkit/1.12.1/webkit-1.12.1.aar 18a0a51ad129e0c8563f031d46c8a7e61169f56ae84e562a0d75686941262111
(cd "$tmp" && jar xf "$deps/web.aar" classes.jar && mv classes.jar webkit.jar)
