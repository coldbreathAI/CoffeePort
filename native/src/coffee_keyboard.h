// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

// Publish only foreground channel zero while a guest has initialized KBD.
// Neither key reports nor derived characters are sent to diagnostics or disk.
namespace coffee_keyboard {
using Bits=std::array<uint64_t,4>;
struct Event {
    uint8_t hid{};
    bool down{};
    uint16_t text{};
    int action{2};
};
struct Queue {
    std::array<Event,128> items{};
    unsigned head{},count{};
    void push(Event e) {
        if(count==items.size())pop();
        items[(head+count++)%items.size()]=e;
    }
    Event pop(){
        if(!count)return {};
        auto e=items[head];items[head]={};
        head=(head+1)%items.size();--count;
        return e;
    }
};
inline std::mutex guard;
inline std::atomic<bool> requested{};
inline Bits held{},suppressed{};
inline Queue events,callbacks;
inline bool connected{},awaitingFocus{};
inline uint64_t generation{};
inline void reset(bool enabled) {
    std::lock_guard lock(guard);
    ++generation;
    requested.store(enabled);
    connected=false;awaitingFocus=false;held={};suppressed={};events={};callbacks={};
}
inline uint16_t character(unsigned key,uint64_t m) {
    const bool shift=m&2,caps=m&256;
    if(m&0x1d)return 0;
    if(key>=4&&key<=29)return uint16_t(((shift!=caps)?'A':'a')+key-4);
    if(key>=30&&key<=39)return (shift?"!@#$%^&*()":"1234567890")[key-30];
    if(key>=40&&key<=44)return "\r\x1b\b\t "[key-40];
    if(key>=45&&key<=56)return (shift?"_+{}|~:\"~<>?":"-=[]\\#;'`,./")[key-45];
    if(key==88)return '\r';
    if(m&1024){
        if(key>=89&&key<=97)return uint16_t('1'+key-89);
        if(key==98)return '0';
        if(key==99)return '.';
    }
    return 0;
}
inline void sample(const Bits& keys,uint64_t modifiers,bool focused) {
    std::lock_guard lock(guard);
    if(!requested.load())return;
    if(!focused){
        if(connected){++generation;events={};callbacks={};callbacks.push({0,false,0,1});}
        connected=false;awaitingFocus=true;held={};suppressed={};
        return;
    }
    // A key already down on return may belong to a different application.
    // Suppress it through key-up while accepting other, fresh key presses.
    if(awaitingFocus){suppressed=keys;awaitingFocus=false;}
    for(unsigned group=0;group<4;++group){
        suppressed[group]&=keys[group];
        const uint64_t visible=keys[group]&~suppressed[group];
        uint64_t changes=held[group]^visible;
        held[group]=visible;
        for(unsigned i=0;changes;++i,changes>>=1){
            if(!(changes&1))continue;
            unsigned key=group*64+i;
            if(key<4||key>231)continue;
            if(!connected){callbacks.push({0,false,0,0});connected=true;}
            bool down=(visible>>i)&1;
            Event e{uint8_t(key),down,uint16_t(down?character(key,modifiers):0),2};
            events.push(e);callbacks.push(e);
        }
    }
}
}
