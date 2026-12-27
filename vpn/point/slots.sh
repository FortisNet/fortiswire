# Sourced in the disposable gateway namespace tests. Optionally exercise
# the actual Node OS wrappers and native controller, including execve.
if test -n "${FW_NATIVE_CONTROLLER:-}"; then
  image_files="$root/../../node-os/image/files"
  docker exec "$b" sh -ec 'mkdir -p /usr/libexec/fortis; cp fortiswired /usr/libexec/fortis/'
  docker cp "$FW_NATIVE_CONTROLLER" "$b:/usr/libexec/fortis/native-controller"
  docker cp "$image_files/manage-native-node.sh" "$b:/usr/libexec/fortis/manage-native-node.sh"
  docker cp "$image_files/fortis" "$b:/usr/bin/fortis"
  docker exec "$b" sh -ec 'fortis vpn help'
  vpn() { docker exec "$b" /usr/bin/fortis vpn "$@"; }
else
  vpn() { docker exec "$b" ./fortiswired --capacity "$@"; }
fi
