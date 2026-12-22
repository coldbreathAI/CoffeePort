// SPDX-License-Identifier: MPL-2.0
// Guest account and access point queries for a local, disconnected console.
// The offline profile has a save slot, but no network ID or server credentials.
namespace cafe_offline {
// The guest has one committed save slot. It has never been linked to
// a remote account. A missing slot is distinct from a deleted account.
struct Player {
    uint8_t slot, familySlot;
    enum class Link { None, Active, Deleted } link;
    bool cached;
};
constexpr Player player{1,1,Player::Link::None,false};
static const Player* find(uint32_t slot) {
    return slot<=255 && local_slot(uint8_t(slot)) ? &player : nullptr;
}
static bool linked(uint32_t slot,Player::Link state) {
    const auto* p=find(slot);
    return p && p->link==state;
}
static bool cached(uint32_t slot) {
    const auto* p=find(slot);
    return p && p->cached;
}
static void missing_text(Cpu* c) {
    const auto out = arg(c,0);
    if (writable_buffer(out,1)) st8(out,0);
    ret(c,unavailable);
}
static void connection(Cpu* c, bool with_type) {
    const auto out = arg(c,0);
    if (!writable_buffer(out,1)) { ret(c,unavailable); return; }
    st8(out,0);
    // Interface type has no valid value when there is no connection.
    if (with_type && arg(c,1)) {
        const auto type = arg(c,1);
        if ((type&3) || !writable_buffer(type,4)) { ret(c,unavailable); return; }
        st32(type,0);
    }
    ret(c,0);
}
}
HLE(nn_act, GetDefaultAccount__Q2_2nn3actFv) { ret(c,cafe_offline::player.slot); }
HLE(nn_act, GetParentalControlSlotNo__Q2_2nn3actFv) { ret(c,cafe_offline::player.familySlot); }
HLE(nn_act, IsCommitted__Q2_2nn3actFv) { ret(c,cafe_offline::find(0xfe)!=nullptr); }
HLE(nn_act, IsCommittedEx__Q2_2nn3actFUc) { ret(c,cafe_offline::find(arg(c,0))!=nullptr); }
HLE(nn_act, IsPasswordCacheEnabled__Q2_2nn3actFv) { ret(c,cafe_offline::cached(0xfe)); }
HLE(nn_act, IsPasswordCacheEnabledEx__Q2_2nn3actFUc) { ret(c,cafe_offline::cached(arg(c,0))); }
HLE(nn_act, IsServerAccountActive__Q2_2nn3actFv) {
    ret(c,cafe_offline::linked(0xfe,cafe_offline::Player::Link::Active));
}
HLE(nn_act, IsServerAccountActiveEx__Q2_2nn3actFUc) {
    ret(c,cafe_offline::linked(arg(c,0),cafe_offline::Player::Link::Active));
}
HLE(nn_act, IsServerAccountDeleted__Q2_2nn3actFv) {
    ret(c,cafe_offline::linked(0xfe,cafe_offline::Player::Link::Deleted));
}
HLE(nn_act, IsServerAccountDeletedEx__Q2_2nn3actFUc) {
    ret(c,cafe_offline::linked(arg(c,0),cafe_offline::Player::Link::Deleted));
}
HLE(nn_act, GetAccountIdEx__Q2_2nn3actFPcUc) { cafe_offline::missing_text(c); }
HLE(nn_act, GetAccountId__Q2_2nn3actFPc) { cafe_offline::missing_text(c); }
HLE(nn_act, GetNfsPasswordEx__Q2_2nn3actFPcUc) { cafe_offline::missing_text(c); }
HLE(nn_act, GetNfsPassword__Q2_2nn3actFPc) { cafe_offline::missing_text(c); }
HLE(nn_act, GetPrincipalIdEx__Q2_2nn3actFPUiUc) { reply_word(c,0,unavailable); }
HLE(nn_act, IsNetworkAccountEx__Q2_2nn3actFUc) {
    ret(c,cafe_offline::linked(arg(c,0),cafe_offline::Player::Link::Active));
}
HLE(nn_act, GetHostServerSettings__Q2_2nn3actFP11ACTNnasTypeP10ACTNfsTypePUcUc) {
    // No host configuration exists. Leave both opaque enum outputs untouched.
    if (writable_buffer(arg(c,2),1)) st8(arg(c,2),0);
    ret(c,unavailable);
}
HLE(nn_ac, GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status) { reply_word(c,failed); }
HLE(nn_ac, GetAssignedGateway__Q2_2nn2acFPUl) { reply_word(c,0,unavailable); }
HLE(nn_ac, GetAssignedPreferedDns__Q2_2nn2acFPUl) { reply_word(c,0,unavailable); }
HLE(nn_ac, GetAssignedAlternativeDns__Q2_2nn2acFPUl) { reply_word(c,0,unavailable); }
HLE(nn_ac, IsApplicationConnected__Q2_2nn2acFPb) { cafe_offline::connection(c,false); }
HLE(nn_ac, IsApplicationConnected__Q2_2nn2acFPbPQ3_2nn2ac6ApType) { cafe_offline::connection(c,true); }
HLE(nn_ac, IsApplicationConnected__Q2_2nn2acFPbPQ3_2nn2ac7NicType) { cafe_offline::connection(c,true); }
HLE(nn_ac, IsConnected__Q2_2nn2acFPbPQ3_2nn2ac6ApType) { cafe_offline::connection(c,true); }
HLE(nn_ac, IsConnected__Q2_2nn2acFPbPQ3_2nn2ac7NicType) { cafe_offline::connection(c,true); }
// BOSS initialization fails on this backend. No scheduled tasks have a lease.
HLE(nn_boss, RestoreLifeTime__Q3_2nn4boss4TaskFv) { ret(c,unavailable); }
HLE(nn_boss, GetLifeTimeSec__Q3_2nn4boss4TaskCFv) { ret(c,0); }
HLE(nn_boss, GetRemainingLifeTimeSec__Q3_2nn4boss4TaskCFv) { ret(c,0); }
// The offline user has no friend service. Never retain or transmit play records.
HLE(nn_fp, AddRecentPlayRecord__Q2_2nn2fpFPCQ3_2nn2fp16RecentPlayRecordUi) { ret(c,unavailable); }
HLE(nn_fp, AddRecentPlayRecordEx__Q2_2nn2fpFPCQ3_2nn2fp18RecentPlayRecordExUi) { ret(c,unavailable); }
HLE(nn_fp, GetRecentPlayRecord__Q2_2nn2fpFPQ3_2nn2fp18RecentPlayRecordExPUiUiT3) {
    const auto count=arg(c,1);
    if (!(count&3) && writable_buffer(count,4)) st32(count,0);
    ret(c,unavailable);
}
HLE(nn_fp, DeleteRecentPlayRecordAll__Q2_2nn2fpFv) { ret(c,unavailable); }
HLE(nn_fp, IsRecentPlayRecordCorrupted__Q2_2nn2fpFv) { ret(c,0); }
