#!/bin/sh
# Exercise only copied job bodies, with fake services and a temporary mount.
set -eu
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir "$t/kindle-calendar"
job() {
    sed -n "/^$1 script$/,/^end script$/p" "$2" |
        sed "1d;\$d;s|/tmp/|$t/|g;s|/mnt/us|$t|g" > "$3"
    test -s "$3"
}
job pre-start deploy/disable-kindle-services.conf "$t/pre"
job pre-start deploy/kindle-calendar.conf "$t/check"
job post-stop deploy/kindle-calendar.conf "$t/post"
cp deploy/scripts/disable-kindle-services.sh "$t/disable-kindle-services.sh"
cd "$t"
cat > mock <<'EOF'
#!/bin/sh
case ${0##*/} in
    status) echo "disable-kindle-services start/running" ;;
    sleep|date) ;;
    kv-app) [ "$1" = --help ] && exit "$APP_STATUS" ;;
    *) echo "${0##*/} $*" >> calls ;;
esac
EOF
chmod +x mock disable-kindle-services.sh
for name in sleep date status stop start lipc-set-prop eips; do ln -s mock "$name"; done
ln -s ../mock kindle-calendar/kv-app
run() { PATH="$t" /bin/sh -e "$1"; }
export APP_STATUS=0
if run pre; then exit 1; fi
test ! -e calls
touch kindle-calendar/calendar.conf
if APP_STATUS=1 run pre; then exit 1; fi
test ! -e calls
run pre
run check
grep -q '^stop lab126_gui' calls
ln -sf /bin/sleep sleep
RESULT=ok run post
if grep -q '^eips ' calls; then exit 1; fi
RESULT=failed run post
grep -q '^eips 1 2 Calendar failed to start.*reboot' calls
if grep -Eq '^start |preventScreenSaver 0' calls; then exit 1; fi
echo 'Boot checks passed'
