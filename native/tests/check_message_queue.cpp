// Included by tests/test_message_queue.py after the production queue code.
constexpr uint32_t q = mem::kMem2Start + 0x100;
constexpr uint32_t slots = q + 0x1000, in = q + 0x200, out = q + 0x400;

static void init(uint32_t capacity) {
    call(OSInitMessageQueue, {q, slots, capacity});
}
static bool send(uint32_t word, uint32_t flags = 0, uint32_t p = in, uint32_t queue = q) {
    st32(p, word);
    st32(p + 4, word ^ 0x12345678);
    st32(p + 8, ~word);
    st32(p + 12, 8);  // OS_FUNCTION_TYPE_FS_CMD_ASYNC
    return call(OSSendMessage, {queue, p, flags}).r[3];
}
static bool recv(uint32_t p = out, uint32_t flags = 0, uint32_t queue = q) {
    return call(OSReceiveMessage, {queue, p, flags}).r[3];
}
static void check(uint32_t p, uint32_t word) {
    assert(ld32(p) == word && ld32(p + 4) == (word ^ 0x12345678));
    assert(ld32(p + 8) == ~word && ld32(p + 12) == 8);
}
static void state(uint32_t head, uint32_t count) {
    assert(ld32(q + 0x34) == head && ld32(q + 0x38) == count);
}
static void wait_for_block(bool receiver) {
    HQueue* hq = g_queues.get(q);
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    for (;;) {
        {
            std::lock_guard lk(hq->m);
            if (receiver ? hq->receivers : hq->senders) return;
        }
        assert(std::chrono::steady_clock::now() < deadline);
        std::this_thread::yield();
    }
}
static void layout() {
    std::memset(mem::ptr(q - 4), 0xCC, 0x80);
    std::memset(mem::ptr(slots - 4), 0xA5, 0x40);
    call(OSInitMessageQueueEx, {q, slots, 3, q + 0x90});
    assert(ld32(q) == 0x6D536751 && ld32(q + 4) == q + 0x90);
    assert(ld32(q + 0x14) == q && ld32(q + 0x24) == q);
    assert(ld32(q + 0x0C) == 0 && ld32(q + 0x1C) == 0);
    assert(ld32(q + 0x2C) == slots && ld32(q + 0x30) == 3);
    assert(ld32(slots) == 0xA5A5A5A5);
    state(0, 0);
    st32(out, 42);
    assert(!call(OSPeekMessage, {q, out}).r[3] && !recv() && ld32(out) == 42);
    assert(send(1) && send(2) && send(3, 2) && !send(4));
    state(2, 3);
    check(slots, 1);
    check(slots + 16, 2);
    check(slots + 32, 3);
    assert(call(OSPeekMessage, {q, out}).r[3]);
    check(out, 3);
    state(2, 3);
    assert(recv());
    check(out, 3);
    state(0, 2);
    // Guest slot contents, not a second copy, are visible on receive.
    st32(slots, 999);
    assert(recv() && ld32(out) == 999);
    assert(send(4) && send(5));
    for (auto value : {2, 4, 5}) {
        assert(recv());
        check(out, value);
    }
    state(1, 0);
    assert(ld32(q - 4) == 0xCCCCCCCC && ld32(q + 0x3C) == 0xCCCCCCCC);
    assert(ld32(q + 0x40) == 0xCCCCCCCC && ld32(slots - 4) == 0xA5A5A5A5);
    assert(ld32(slots + 48) == 0xA5A5A5A5);
    init(1);
    assert(!ld32(q + 4) && send(5, 2) && !send(6));
    state(0, 1);
    assert(recv());
    check(out, 5);
    state(0, 0);

    // Two entries immediately after the 0x3c-byte header. Some middleware
    // allocates 0x5c bytes for the entire object, without 16-byte padding.
    st32(q + 0x5C, 0xF00DBAAD);
    call(OSInitMessageQueue, {q, q + 0x3C, 2});
    assert(send(6) && send(7) && !send(8));
    check(q + 0x3C, 6);
    check(q + 0x4C, 7);
    assert(ld32(q + 0x5C) == 0xF00DBAAD);
    assert(recv() && recv());
    state(0, 0);
}
static void system_queue() {
    uint32_t queues[3]{};
    for (int i = 0; i < 3; ++i) {
        threads::core = i;
        queues[i] = call(OSGetDefaultAppIOQueue, {}).r[3];
        assert(queues[i] && ld32(queues[i] + 0x30) == 256);
        assert(send(100+i, 0, in, queues[i]));
    }
    for (int i = 2; i >= 0; --i) {
        threads::core = i;
        assert(call(OSGetDefaultAppIOQueue, {}).r[3] == queues[i]);
        assert(recv(out, 0, queues[i]));
        check(out, 100+i);
    }
    init(3);
    const uint32_t sys = call(OSGetSystemMessageQueue, {}).r[3];
    assert(sys && sys == call(OSGetSystemMessageQueue, {}).r[3]);
    assert(ld32(sys + 0x30) == 16 && ld32(sys + 0x2C) == sys + 0x40);
    assert(send(8) && send(32, 2, in, sys));
    check(sys + 0x40 + 15 * 16, 32);
    assert(ld32(sys + 0x34) == 15 && ld32(sys + 0x38) == 1);
    state(0, 1);
    assert(recv(out, 0, sys));
    check(out, 32);
    assert(!ld32(sys + 0x34) && !ld32(sys + 0x38));
    assert(recv());
    check(out, 8);
}
static void invalid() {
    assert(!send(1, 1) && !recv(out, 1));  // uninitialized
    for (uint32_t p : {0u, 3u, q + 2, mem::kMem2End - 8, UINT32_MAX - 3}) {
        call(OSInitMessageQueue, {p, slots, 2});
        call(OSInitMessageQueue, {q, p, 2});
        assert(!call(OSSendMessage, {p, in, 1}).r[3]);
        assert(!call(OSReceiveMessage, {p, out, 1}).r[3]);
        assert(!call(OSPeekMessage, {p, out}).r[3]);
    }
    for (auto n : {0u, UINT32_MAX, 0x10000001u}) init(n);
    assert(!ld32(q));
    init(2);
    assert(send(10));
    for (uint32_t p : {0u, 3u, q, q + 4, mem::kMem2End - 4, UINT32_MAX - 3}) {
        assert(!call(OSSendMessage, {q, p, 1}).r[3]);
        assert(!call(OSReceiveMessage, {q, p, 1}).r[3]);
        assert(!call(OSPeekMessage, {q, p}).r[3]);
    }
    state(0, 1);
    st32(q + 0x2C, 0xFFFFF000);
    assert(!recv() && !send(1));
    st32(q + 0x2C, slots);
    st32(q + 0x30, 0);
    assert(!send(2) && !recv());
    st32(q + 0x30, 2);
    assert(recv());
    check(out, 10);
}
static void blocking() {
    init(1);
    std::thread receiver([] { assert(recv(out, 1)); });
    wait_for_block(true);
    assert(send(11));
    receiver.join();
    check(out, 11);
    assert(send(12));
    std::thread sender([] { assert(send(13, 1)); });
    wait_for_block(false);
    assert(call(OSPeekMessage, {q, out}).r[3]);
    check(out, 12);
    assert(recv());
    sender.join();
    assert(recv());
    check(out, 13);
    std::thread stale_reader([] { assert(!recv(out, 1)); });
    wait_for_block(true);
    init(1);
    assert(send(14));
    stale_reader.join();
    std::thread stale_writer([] { assert(!send(15, 1)); });
    wait_for_block(false);
    init(2);
    stale_writer.join();
    state(0, 0);
}
static void deferred() {
    init(16);
    g_sched_on = true;
    std::thread receiver([] { assert(recv(out, 1)); });
    wait_for_block(true);
    assert(send(0x81234567) && g_deferred_any.load());
    flush_deferred_wakes();
    receiver.join();
    check(out, 0x81234567);
    assert(!g_deferred_any.load());
    state(1, 0);
}
static void concurrent() {
    constexpr int n = 4, jobs = 2048;
    init(7);
    std::array<std::atomic<int>, n * jobs> seen{};
    std::thread producers[n], consumers[n];
    for (int i = 0; i < n; ++i) {
        producers[i] = std::thread([i] {
            for (int j = 0; j < jobs; ++j) assert(send(i * jobs + j, 1, in + 16 * i));
        });
        consumers[i] = std::thread([&, i] {
            const auto dst = out + 16 * i;
            for (int j = 0; j < jobs; ++j) {
                assert(recv(dst, 1));
                const auto k = ld32(dst);
                check(dst, k);
                assert(k < seen.size() && ++seen[k] == 1);
            }
        });
    }
    for (auto& worker : producers) worker.join();
    for (auto& worker : consumers) worker.join();
    for (auto& value : seen) assert(value == 1);
    state(n * jobs % 7, 0);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    if (!std::strcmp(argv[1], "layout")) layout();
    else if (!std::strcmp(argv[1], "system")) system_queue();
    else if (!std::strcmp(argv[1], "invalid")) invalid();
    else if (!std::strcmp(argv[1], "blocking")) blocking();
    else if (!std::strcmp(argv[1], "deferred")) deferred();
    else if (!std::strcmp(argv[1], "concurrent")) concurrent();
    else return 2;
}
