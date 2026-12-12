# qnx-run0: first QNX boot, case A only (superseded)

Dec 12, 2026, 16:02 UTC: the first measurement in a QNX 8.0 guest (the `image-plain` image, no pinning). The servo ran alone for 300 s with 717 late cycles out of 299,616, and a maximum wake latency of 1,005 µs.

Case B failed at the time for two reasons. The model had not been copied into the guest. And `ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET_INHERIT)` with mask 0xe returned EINVAL: QNX 8.0 only accepts a runmask that equals a scheduling cluster. That led to the `llm:0xe` cluster (`qnx/opt_scripts/opt_clusters`) and `pthread_cluster_set_and_inherit()` in `src/platform/platform_qnx.c`. See `../qnx-run2/` for the real results.
