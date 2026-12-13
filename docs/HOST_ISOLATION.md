# Host isolation for the QNX VM (needs root; not applied)

Everything in `docker/run-qemu.sh` runs without root: one host core per vCPU,
`-overcommit cpu-pm=on`, the servo's vCPU alone in its own L3 complex at
nice −20, and `--cpu-shares` at its maximum. What is left (0–5 late cycles per
120 s in both A and B on the dev host, Dec 12) lines up in time with the host
preempting one of the *other* vCPUs for 1–30 ms. Host services and kernel
threads still run on the VM's cores. A QNX vCPU descheduled by the host can
hold up the servo's vCPU too.

Two root-level changes remove that. Neither has been applied. Both assume the
7-vCPU layout `QNX_SMP=7 QNX_CPUSET=3-8,11 QNX_RT_CORE=11` on the Ryzen 9
3900X (12 cores, SMT off), with host work moved to cores 0–2 and 9–10.

## Step 1: fence host services off the VM cores (no reboot)

Start the VM in its own slice, so that fencing `system.slice` does not fence
the VM:

```sh
docker rm -f qnx-qemu
QNX_CGROUP_PARENT=qnx.slice QNX_SMP=7 QNX_CPUSET=3-8,11 QNX_RT_CORE=11 \
  HEADLESS=1 docker/run-qemu.sh ~/hackathons/qnx/image7/output
```

Then as root (`--runtime` means nothing survives a reboot):

```sh
sudo systemctl set-property --runtime system.slice AllowedCPUs=0-2,9-10
sudo systemctl set-property --runtime user.slice   AllowedCPUs=0-2,9-10
sudo systemctl set-property --runtime init.scope   AllowedCPUs=0-2,9-10
```

- **What it changes:** every service, container (Dagster, Postgres, alloy,
  victoria-metrics …) and login session is limited to 5 cores while the VM
  runs. Its 7 cores are then left to the vCPUs, kernel threads and IRQs.
- **Expected:** most of the remaining host preemptions of vCPU1–6 go away.
  Kernel threads, IRQs and the timer tick remain.
- **Revert:** run the same three commands with `AllowedCPUs=` (empty), or reboot.

## Step 2: kernel isolation (reboot)

In `/etc/default/grub`:

```
GRUB_CMDLINE_LINUX_DEFAULT="isolcpus=domain,managed_irq,3-8,11 nohz_full=3-8,11 rcu_nocbs=3-8,11 irqaffinity=0-2,9-10"
```

then `sudo update-grub && sudo reboot`.

- `isolcpus=domain,managed_irq`: the scheduler never load-balances anything
  onto these cores, and managed device IRQs avoid them. Only explicitly pinned
  threads (the vCPUs) run there.
- `nohz_full`: no periodic tick on a core running a single task.
  `rcu_nocbs`: RCU callbacks run elsewhere.
- `irqaffinity`: the default IRQ affinity is limited to the housekeeping cores.
- **Expected:** the host can no longer preempt any vCPU except for unavoidable
  kernel work. The remaining misses would then be the guest's own.
- **Cost:** on every boot, 7 of the 12 cores are reserved for whatever pins
  to them, even with the VM stopped. Everything else on the dev host shares 5 cores.
- **Revert:** restore `GRUB_CMDLINE_LINUX_DEFAULT=""`, `sudo update-grub`,
  reboot.

## Also possible

The 3900X exposes AMD L3 CAT and memory bandwidth allocation (`cat_l3`, `mba`
in `/proc/cpuinfo`). Through `resctrl` (root), the LLM vCPUs' L3 share and
memory bandwidth could be capped so that the servo's core keeps its share.
This is untested here.
