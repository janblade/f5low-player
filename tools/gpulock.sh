# usage: gpulock.sh <command...>  runs it while holding H:/Temp/gpu-test.lock; gives up after 90 s
L=/h/Temp/gpu-test.lock
for i in $(seq 90); do
  if ( set -o noclobber; echo "f5low-player main session $$" > "$L" ) 2>/dev/null; then trap 'rm -f "$L"' EXIT; "$@"; exit $?; fi
  sleep 1
done
echo "GPU lock held by: $(cat $L)"; exit 75
