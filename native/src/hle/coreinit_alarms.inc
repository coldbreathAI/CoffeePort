// OSSetAlarmEx can redirect delivery to a user-managed alarm queue.
// The ordinary alarm worker remains the sole time source. Timed entries
// carry their destination in OSAlarm.alarmQueue so live state snapshots
// retain routing without embedding host pointers or another event source.
namespace cafe_alarms {
static bool queue(uint32_t q) {
    return cafe_sync::mapped(q, 0x24) && ld32(q) == 0x614c6d51;
}
static bool valid(uint32_t p) {
    return cafe_sync::mapped(p, 0x58) && ld32(p) == 0x614c724d;
}
static bool linked(uint32_t p, uint32_t q) {
    return valid(p) && ld32(p + 0x50) == q && ld32(p + 0x3c) == 2;
}
// All link changes run under g_alarm_mutex. Verify both neighbours before
// touching either side of a list supplied by the guest.
static bool unlink_alarm(uint32_t p, uint32_t q) {
    if (!queue(q) || !linked(p, q)) return false;
    const auto left = ld32(p + 0x20), right = ld32(p + 0x24);
    if (left == p || right == p || (left && left == right) ||
        (left && !linked(left, q)) || (right && !linked(right, q))) return false;
    const auto prev = left ? left + 0x24 : q + 0x1c;
    const auto next = right ? right + 0x20 : q + 0x20;
    if (ld32(prev) != p || ld32(next) != p) return false;
    st32(prev, right);
    st32(next, left);
    st64(p + 0x20, 0);
    st32(p + 0x3c, 0);
    st32(p + 0x50, 0);
    return true;
}
static bool enqueue(uint32_t p, uint32_t q) {
    if (!queue(q) || !valid(p)) return false;
    const auto head = ld32(q + 0x1c), tail = ld32(q + 0x20);
    if ((!head != !tail) || (head && (!linked(head, q) || ld32(head + 0x20))) ||
        (tail && (!linked(tail, q) || ld32(tail + 0x24)))) return false;
    st32(p + 0x20, tail);
    st32(p + 0x24, 0);
    st32(tail ? tail + 0x24 : q + 0x1c, p);
    st32(q + 0x20, p);
    st32(p + 0x3c, 2);
    st32(p + 0x54, 0);
    return true;
}
static uint64_t next(uint64_t start, uint64_t period, uint64_t now) {
    if (!period || start >= now) return start;
    const auto delta = period - ((now - start) % period);
    return now <= UINT64_MAX - delta ? now + delta : 0;
}
static bool expire(uint32_t p) {
    if (!valid(p) || ld32(p + 0x3c) != 1) return false;
    const auto q = ld32(p + 0x50);
    if (!q) return false;
    if (!enqueue(p, q)) {
        st32(p + 0x3c, 0);
        st32(p + 0x50, 0);
    }
    g_alarm_serial[p] = 0;
    ++g_alarm_fired[p];
    g_alarm_cv.notify_all();
    return true;
}
static void set(Cpu* c, bool periodic) {
    const auto p = arg(c, 0), cb = c->r[periodic ? 9 : 7], q = c->r[periodic ? 10 : 8];
    const auto when = arg64(c, 5), period = periodic ? arg64(c, 7) : 0;
    if (!valid(p) || (q && (!queue(q) || (p < q + 0x24 && q < p + 0x58))) ||
        (cb && ((cb & 3) || !dispatch::lookup(cb))) || when > INT64_MAX ||
        (periodic && (!period || period > INT64_MAX))) { ret(c, 0); return; }
    if (!q) {
        if (periodic) hle_impl_coreinit_OSSetPeriodicAlarm(c);
        else hle_impl_coreinit_OSSetAlarm(c);
        return;
    }
    const auto now = timebase::guest_now();
    const auto start = periodic ? os_time::to_guest(when) : now + when;
    const auto deadline = next(start, period, now);
    if ((!periodic && start < now) || (periodic && !deadline && now)) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(g_alarm_mutex);
    if (ld32(p + 0x3c) == 2 && !unlink_alarm(p, ld32(p + 0x50))) { ret(c, 0); return; }
    st32(p + 0x0c, cb);
    st64(p + 0x18, deadline);
    st64(p + 0x28, period);
    st64(p + 0x30, start);
    st32(p + 0x3c, 1);
    st32(p + 0x50, q);
    arm_alarm_locked(p, timebase::to_host(deadline), 0, cb);
    ret(c, 1);
}
}
HLE(coreinit, OSSetAlarmEx) { cafe_alarms::set(c, false); }
HLE(coreinit, OSSetPeriodicAlarmEx) { cafe_alarms::set(c, true); }
HLE(coreinit, OSGetAlarmFromQueue) {
    using namespace cafe_alarms;
    const auto q = arg(c, 0), out = arg(c, 1), ctx = arg(c, 2);
    if (!queue(q) || !cafe_sync::mapped(out, 4) || !cafe_sync::mapped(ctx, 4)) {
        ret(c, 0);
        return;
    }
    std::unique_lock<std::mutex> hold(g_alarm_mutex);
    if (!arg(c, 3) && !ld32(q + 0x1c))
        park_wait(hold, g_alarm_cv, [&] { return ld32(q + 0x1c) != 0; }, W_SLEEPQ, q);
    const auto p = ld32(q + 0x1c);
    if (!p || !unlink_alarm(p, q)) { st32(out, 0); st32(ctx, 0); ret(c, 0); return; }
    const auto period = ld64(p + 0x28);
    if (period && period <= INT64_MAX) {
        const auto now = timebase::guest_now();
        const auto due = next(ld64(p + 0x30), period, now);
        const auto deadline = due == now ? now + period : due;
        if (deadline > now) {
            st64(p + 0x18, deadline);
            st32(p + 0x3c, 1);
            st32(p + 0x50, q);
            arm_alarm_locked(p, timebase::to_host(deadline), 0, ld32(p + 0x0c));
        }
    }
    st32(out, p);
    st32(ctx, ld32(p + 0x54));
    ret(c, 1);
}
