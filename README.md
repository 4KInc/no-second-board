# Same Pi, Two Kernels

A robot joint on a Raspberry Pi 5. The same 500 Hz control loop runs on QNX 8.0 and on PREEMPT_RT Linux on the same board, timed from outside the OS with a logic analyzer. On QNX we then crash and freeze the board's own drivers while the loop runs, and count its missed deadlines.

Work in progress for the QNX Global Hackathon (Robotics & Medical). Not a medical device and not certified: an architecture demonstrator.
