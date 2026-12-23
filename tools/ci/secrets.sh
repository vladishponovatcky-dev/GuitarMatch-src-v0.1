#!/bin/bash
# Останавливает сборку, если в код попали ключи, пароли от сервисов или файлы .env.
set -u
bad=$(git ls-files | grep -iE '(^|/)\.env($|\.)|\.(pem|p12|pfx)$|(^|/)id_(rsa|ed25519)$|google-services\.json$|service-?account.*\.json$|(^|/)local\.properties$')
P='(AKIA[0-9A-Z]{16}|AIza[0-9A-Za-z_-]{35}|sk-[A-Za-z0-9_-]{20,}|sk_live_[0-9A-Za-z]{10,}|gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{30,}|hf_[A-Za-z0-9]{25,}|xox[baprs]-[0-9A-Za-z-]{10,}|-----BEGIN [A-Z ]*PRIVATE KEY)'
hits=$(git grep -lIE -e "$P" -- ':!tools/ci/secrets.sh')
if [ -n "$bad$hits" ]; then echo "Здесь похоже лежит секрет, убери его из кода и замени ключ:"; echo "$bad"; echo "$hits"; exit 1; fi
echo "Ключей и файлов .env в коде нет"
