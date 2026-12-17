#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
umask 077

# Берём адреса Wi-Fi и Ethernet, исключая VPN и loopback.
ips=$(ifconfig | awk '/^[^[:space:]]/ {lan = ($1 ~ /^en[0-9]+:$/)}
    lan && $1 == "inet" && $2 !~ /^169\.254\./ {print $2}' | sort -u)
if [[ -z "$ips" ]]; then
    echo "Нет IPv4-адреса Wi-Fi или Ethernet." >&2
    exit 1
fi

# При смене сети сохраняем старую пару для возвращения в прежнюю сеть.
dir="lan/$(echo "$ips" | paste -sd '-' -)"
mkdir -p "$dir"
export PAINT_TLS_CERT="$PWD/$dir/paint-ca.pem"
export PAINT_TLS_KEY="$PWD/$dir/paint-tls.key"
if [[ ! -e "$PAINT_TLS_CERT" && ! -e "$PAINT_TLS_KEY" ]]; then
    san="DNS:localhost,IP:127.0.0.1"
    for ip in $ips; do san="$san,IP:$ip"; done
    tmp=$(mktemp -d "$dir/tmp.XXXXXXXX")
    cat > "$tmp/request.cnf" <<CONFIG
[req]
prompt = no
distinguished_name = name
x509_extensions = extensions
[name]
CN = localhost
[extensions]
subjectAltName = $san
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = serverAuth
CONFIG
    if ! openssl req -new -x509 -sha256 -days 365 -nodes -newkey ec \
        -pkeyopt ec_paramgen_curve:prime256v1 -config "$tmp/request.cnf" \
        -keyout "$tmp/server.key" -out "$tmp/server.pem" 2>"$tmp/openssl.log"; then
        cat "$tmp/openssl.log" >&2
        exit 1
    fi
    unlink "$tmp/openssl.log"
    mv -n "$tmp/server.key" "$PAINT_TLS_KEY"
    mv -n "$tmp/server.pem" "$PAINT_TLS_CERT"
    unlink "$tmp/request.cnf"
    rmdir "$tmp"
fi
if [[ ! -s "$PAINT_TLS_KEY" || ! -s "$PAINT_TLS_CERT" ]]; then
    echo "Неполная пара сертификата и ключа в $dir" >&2
    exit 1
fi
if ! openssl x509 -in "$PAINT_TLS_CERT" -checkend 0 -noout >/dev/null; then
    echo "Сертификат сервера недействителен или просрочен." >&2
    exit 1
fi
if ! cmp -s "$PAINT_TLS_CERT" client/paint-lan.pem; then
    echo "Обновите client/paint-lan.pem в Git из $PAINT_TLS_CERT и пересоберите клиенты." >&2
fi
if [[ ${1:-} == --cert-only ]]; then exit 0; fi

# Клиент сам выбирает порт TLS для регистрации.
if [[ ${2:-0.0.0.0} != 0.0.0.0 ]]; then
    ips=$2
fi
for ip in $ips; do echo "$ip:${1:-54000}"; done
# Стандартная строка сервера содержит адрес привязки и путь к базе.
exec ./out/server/paint_server "$@" >/dev/null
