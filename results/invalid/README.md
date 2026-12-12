# Runs that were stopped and repeated

The target is a QEMU/KVM virtual machine on a shared Windows workstation. When the host ran short of
memory (available RAM below 7 GB), the whole virtual machine was paused with `SIGSTOP` on the QEMU
process and resumed later. A run that was in progress during such a pause is not a measurement of
QNX (the guest clock kept running while no code ran), so it was renamed `invalid_<tag>.*`, kept here,
and run again from the start. Only the repeated runs in `../raw/` are reported.

When the same tag was paused more than once, the later files replaced the earlier ones.
