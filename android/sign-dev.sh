signing="$HOME/.local/share/orbnet-dev"
(umask 077; mkdir -p "$signing")
key="$signing/debug.jks"
if [[ ! -e "$key" && ! -e "$signing/pass" ]]; then
    (umask 077; python3 -c 'import secrets; print(secrets.token_hex(24))' > "$signing/pass")
fi
export ORBNET_DEBUG_PASSWORD="$(cat "$signing/pass")"
if [[ ! -e "$key" ]]; then
    (umask 077; keytool -genkeypair -keystore "$key" -keyalg RSA -keysize 2048 -validity 3650 \
        -storetype PKCS12 -alias debug -storepass:env ORBNET_DEBUG_PASSWORD -keypass:env ORBNET_DEBUG_PASSWORD -dname 'CN=OrbNet Debug')
fi
apk=OrbNet-Android-arm64-debug.apk
"$bt/apksigner" sign --ks "$key" --ks-pass env:ORBNET_DEBUG_PASSWORD --out "$apk" aligned.apk
