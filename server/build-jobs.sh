# Chooses the number of parallel compile jobs from the CPUs and the memory that is really free.
# Sourced by install.sh. Sets: BUILD_CPUS, BUILD_MEM_MB, BUILD_JOBS, BUILD_LOW_MEMORY (0/1).
# Measured (GCC, x86-64): Server.cpp peaks at about 900 MiB; about 560 MiB with the low-memory compiler flags.
SONA_MB_PER_JOB=950
SONA_MB_RESERVE=150
SONA_LOW_MEMORY_BELOW_MB=1400
SONA_LOW_MEMORY_CXXFLAGS="--param ggc-min-expand=10 --param ggc-min-heapsize=32768"

select_build_jobs() {
    local meminfo="${SONA_MEMINFO:-/proc/meminfo}" cg="${SONA_CGROUP_DIR:-}" max cur quota period n
    if [ -z "$cg" ]; then
        cg="/sys/fs/cgroup$(sed -n 's/^0:://p' /proc/self/cgroup 2>/dev/null | head -1)"
        [ -r "$cg/memory.max" ] || cg=/sys/fs/cgroup
    fi
    BUILD_CPUS="${SONA_CPUS:-$(nproc 2>/dev/null || echo 1)}"
    if read -r quota period 2>/dev/null < "$cg/cpu.max" && [ "$quota" != max ] && [ "${period:-0}" -gt 0 ]; then
        n=$(( (quota + period - 1) / period ))
        [ "$n" -ge 1 ] && [ "$n" -lt "$BUILD_CPUS" ] && BUILD_CPUS=$n
    fi
    BUILD_MEM_MB=$(( $(awk '/^MemAvailable:/ {print $2; exit}' "$meminfo") / 1024 ))
    max="$(cat "$cg/memory.max" 2>/dev/null || true)"
    cur="$(cat "$cg/memory.current" 2>/dev/null || true)"
    if [[ "$max" =~ ^[0-9]+$ ]] && [[ "$cur" =~ ^[0-9]+$ ]]; then
        n=$(( (max - cur) / 1048576 ))
        [ "$n" -lt "$BUILD_MEM_MB" ] && BUILD_MEM_MB=$n
    fi
    BUILD_LOW_MEMORY=0
    BUILD_JOBS=$(( (BUILD_MEM_MB - SONA_MB_RESERVE) / SONA_MB_PER_JOB ))
    [ "$BUILD_JOBS" -ge 1 ] || BUILD_JOBS=1
    [ "$BUILD_JOBS" -le "$BUILD_CPUS" ] || BUILD_JOBS=$BUILD_CPUS
    if [ "$BUILD_MEM_MB" -lt "$SONA_LOW_MEMORY_BELOW_MB" ]; then
        BUILD_LOW_MEMORY=1
        BUILD_JOBS=1
    fi
    if [ -n "${SONA_BUILD_JOBS:-}" ]; then
        [[ "$SONA_BUILD_JOBS" =~ ^[1-9][0-9]{0,2}$ ]] || { echo "ERROR: SONA_BUILD_JOBS must be a positive number" >&2; return 1; }
        BUILD_JOBS=$SONA_BUILD_JOBS
    fi
}
