// Linux host test, link with native/src/hle/swkbd.cpp.
// g++ -std=c++20 -pthread -DNEXO_GENERIC -Inative/include -Inative/src ...
#include "runtime.h"
#include "input.h"
#include <cassert>
#include <cstring>
#include <map>
#include <sys/mman.h>
#include <thread>

namespace {
constexpr uint32_t base = 0x10000000, form = base + 64, initial = base + 512;
constexpr uint32_t receiver = form + 0xA8, object = base + 1024, vtable = object + 32;
constexpr uint32_t output = base + 2048, dictionary = base + 4096, callback = 0x02001000;
const auto guest_thread = std::this_thread::get_id();
int notifications = 0;
auto& functions() {
    static std::map<std::string, PpcFunc> names;
    return names;
}
uint32_t call(const char* name, uint32_t argument = 0) {
    Cpu cpu{};
    cpu.r[3] = argument;
    functions().at(name)(&cpu);
    return cpu.r[3];
}
void write(uint32_t address, const std::u16string& text) {
    for (auto ch : text) { st16(address, ch); address += 2; }
    st16(address, 0);
}
std::u16string read(uint32_t address) {
    assert(address);
    std::u16string result;
    for (; ld16(address); address += 2) result.push_back(ld16(address));
    return result;
}
struct Prompt {
    std::u16string initial;
    int limit;
    std::function<void(bool, std::u16string)> done;
};
std::vector<Prompt> requests;
}

HleReg::HleReg(const char* module, const char* symbol, PpcFunc function) {
    assert(!std::strcmp(module, "swkbd"));
    std::string name(symbol);
    assert(functions().emplace(name.substr(0, name.find("__3Rpl")), function).second);
}
namespace mem {
uint32_t runtime_alloc(uint32_t size, uint32_t align) {
    static uint32_t next = kRuntimeStart;
    uint32_t ptr = (next + align - 1) & ~(align - 1);
    next = ptr + size;
    assert(next <= kRuntimeStart + 0x4000);
    return ptr;
}
}
namespace input {
void prompt_text(const std::u16string& text, int limit, std::function<void(bool, std::u16string)> done) {
    requests.push_back({text, limit, std::move(done)});
}
}
namespace dispatch {
PpcFunc lookup(uint32_t address) { return address == callback ? +[](Cpu*) {} : nullptr; }
}
uint32_t guest_call(Cpu*, uint32_t address, std::initializer_list<uint32_t> args) {
    assert(address == callback && std::this_thread::get_id() == guest_thread);
    assert(args.size() == 2 && *args.begin() == object);
    const auto param = *(args.begin() + 1);
    assert(ld32(param) == 0 && ld32(param + 4) == read(output).size());
    // Verify that receiver re-entry does not deadlock.
    assert(call("SwkbdIsDecideOkButton"));
    assert(read(call("SwkbdGetInputFormString")) == read(output));
    ++notifications;
    return 0;
}
void log_msg(const char*, ...) { assert(false && "input service must not log user data"); }

int main() {
    assert(functions().size() == 35);
    for (uint32_t addr : {base, mem::kRuntimeStart})
        assert(mmap(mem::ptr(addr), 0x10000, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == mem::ptr(addr));
    setenv("WWHD_SWKBD_TEXT", "must be ignored", 1);
    assert(!call("SwkbdAppearInputForm", form));
    assert(!call("SwkbdGetInputFormString"));
    assert(call("SwkbdCreate"));
    for (uint32_t invalid : {0u, 3u, 0x05000000u, 0x4FFFFFFCu, 0xFFFFFFF8u}) {
        assert(!call("SwkbdAppearKeyboard", invalid));
        assert(!call("SwkbdAppearInputForm", invalid));
        assert(!call("SwkbdSetReceiver", invalid));
        assert(!call("SwkbdInitLearnDic", invalid));
        assert(!call("SwkbdGetDrawStringInfo", invalid));
    }
    assert(requests.empty());
    assert(call("SwkbdInitLearnDic", dictionary));
    assert(ld32(dictionary) == 0x4E4A4443 && ld32(dictionary + 0xA45C) == 0x4E4A4443);
    st32(form + 0xC8, 0xFFFF0000);
    assert(!call("SwkbdAppearInputForm", form));
    st32(form + 0xC8, initial);
    st32(form + 0xD0, 5);
    write(initial, u"Mañana");
    assert(call("SwkbdAppearInputForm", form));
    assert(requests.size() == 1 && requests[0].initial == u"Mañan" && requests[0].limit == 5);
    assert(!call("SwkbdAppearInputForm", form));
    assert(call("SwkbdGetStateKeyboard") == 2 && call("SwkbdGetStateInputForm") == 2);
    assert(!call("SwkbdIsDecideOkButton") && !call("SwkbdIsDecideCancelButton"));
    std::thread([] { requests[0].done(true, u"字%é😀Z"); }).join();
    assert(!call("SwkbdIsDecideOkButton"));
    call("SwkbdCalc");
    assert(call("SwkbdIsDecideOkButton") && !call("SwkbdIsDecideCancelButton"));
    assert(read(call("SwkbdGetInputFormString")) == u"字%é😀");
    assert(call("SwkbdDisappearInputForm"));
    assert(!call("SwkbdGetStateKeyboard"));
    assert(call("SwkbdAppearInputForm", form));
    const auto old = requests.back().done;
    assert(call("SwkbdDisappearInputForm"));
    assert(call("SwkbdAppearInputForm", form));
    old(true, u"late");
    call("SwkbdCalc");
    assert(!call("SwkbdIsDecideOkButton"));
    requests.back().done(false, u"ignored");
    call("SwkbdCalc");
    assert(call("SwkbdIsDecideCancelButton"));
    assert(read(call("SwkbdGetInputFormString")) == u"Mañan");
    assert(call("SwkbdDisappearInputForm"));
    st32(receiver, object);
    st32(receiver + 4, 0x4FFFFFFEu);
    st32(receiver + 8, 6);
    st32(receiver + 12, 4);
    assert(!call("SwkbdAppearKeyboard", form));
    st32(receiver + 4, output);
    st32(object, vtable);
    st32(vtable + 12, callback);
    write(output, u"abc");
    st16(output + 12, 0xBEEF);
    assert(call("SwkbdAppearKeyboard", form));
    assert(call("SwkbdIsKeyboardTarget", object));
    assert(!call("SwkbdGetStateInputForm") && requests.back().limit == 4);
    assert(requests.back().initial == u"abc");
    requests.back().done(true, u"xyz😀");
    assert(read(output) == u"abc");
    call("SwkbdCalc");
    call("SwkbdCalc");
    assert(read(output) == u"xyz" && ld16(output + 12) == 0xBEEF && notifications == 1);
    assert(call("SwkbdDisappearKeyboard"));
    assert(call("SwkbdSetReceiver", receiver));
    assert(call("SwkbdAppearInputForm", form));
    call("SwkbdSetEnableOkButton", 0);
    requests.back().done(true, u"test");
    call("SwkbdCalc");
    assert(call("SwkbdIsDecideCancelButton") && read(output) == u"xyz" && notifications == 1);
    call("SwkbdDestroy");
    assert(!call("SwkbdGetInputFormString") && !call("SwkbdGetStateKeyboard"));
    assert(call("SwkbdCreate") && call("SwkbdAppearKeyboard", form));
    const auto stale = requests.back().done;
    call("SwkbdDestroy");
    stale(true, u"old");
    call("SwkbdCalc");
    assert(read(output) == u"xyz" && notifications == 1);
    assert(call("SwkbdCreate"));
    st32(object, 0xFFFFFFF0u);
    assert(call("SwkbdAppearKeyboard", form));
    requests.back().done(true, u"new");
    call("SwkbdCalc");
    assert(read(output) == u"new" && notifications == 1);
    std::puts("swkbd: 35 exports, form, receiver, callbacks, UTF-16, cancellation and memory checks passed");
}
