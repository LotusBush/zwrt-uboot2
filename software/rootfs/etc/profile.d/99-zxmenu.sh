# zx-uboot: auto-launch TTL recovery menu on the serial console.
# Do NOT use `tty`: minimal busybox has no tty applet here.
# Detect console via /proc/self/fd/0 (same method as /usr/libexec/login.sh).
case "$-" in *i*) ;; *) return 0 2>/dev/null || exit 0 ;; esac
[ -n "$SSH_TTY" ] && return 0 2>/dev/null || exit 0
_tty=$(readlink /proc/self/fd/0 2>/dev/null)
case "$_tty" in
  /dev/ttyAMA0|/dev/console|/dev/ttyS0|/dev/tty[0-9]*)
    [ -x /sbin/zxmenu ] && exec /sbin/zxmenu
    ;;
esac
