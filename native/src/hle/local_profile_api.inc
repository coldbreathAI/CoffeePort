// SPDX-License-Identifier: MPL-2.0
// A single guest profile shared by offline titles. No host account identifiers.
namespace local_profile {
constexpr uint8_t uuid[16] = {0x43,0x50,0x4c,0x4f,0x43,0x41,0x40,0x01,
                              0x80,0x00,0x00,0x00,0x80,0x00,0x00,0x01};
static void get(Cpu* c, uint32_t slot) {
    const auto out=arg(c,0);
    if(slot>255 || !local_slot(uint8_t(slot)) || !writable_buffer(out,sizeof(uuid))){
        ret(c,unavailable);return;
    }
    std::memcpy(mem::ptr(out),uuid,sizeof(uuid));
    ret(c,0);
}
static void slot(Cpu* c) {
    const auto src=arg(c,0);
    ret(c,cafe_sync::mapped(src,16)&&!std::memcmp(mem::ptr(src),uuid,16)?1:0);
}
static void menu(Cpu* c) {
    const bool enable=arg(c,0)!=0;
    home_menu_enabled.store(enable);
    background_enabled.store(enable);
    ret(c,0);
}
}
HLE(nn_act, GetUuid__Q2_2nn3actFP7ACTUuid) { local_profile::get(c,1); }
HLE(nn_act, GetUuid__Q2_2nn3actFP7ACTUuidUi) { local_profile::get(c,1); }
HLE(nn_act, GetUuidEx__Q2_2nn3actFP7ACTUuidUc) { local_profile::get(c,arg(c,1)); }
HLE(nn_act, GetUuidEx__Q2_2nn3actFP7ACTUuidUcUi) { local_profile::get(c,arg(c,1)); }
HLE(nn_act, GetSlotNoEx__Q2_2nn3actFRC7ACTUuid) { local_profile::slot(c); }
HLE(nn_act, GetSlotNoEx__Q2_2nn3actFRC7ACTUuidUi) { local_profile::slot(c); }
// The offline player has no configured geographic address.
HLE(nn_act, GetSimpleAddressId__Q2_2nn3actFv) { ret(c,0); }
HLE(nn_act, GetSimpleAddressIdEx__Q2_2nn3actFPUiUc) {
    if (arg(c,1)>255 || !local_slot(uint8_t(arg(c,1)))) { ret(c,unavailable);return; }
    reply_word(c,0);
}
HLE(nn_ndm, EnableHomeButtonMenuAndBgProcess__Q2_2nn3ndmFi) { local_profile::menu(c); }
HLE(nn_ndm, NDMEnableHomeButtonMenuAndBgProcess) { local_profile::menu(c); }
HLE(nn_nfp, GetErrorCode__Q2_2nn3nfpFRCQ2_2nn6Result) {
    const auto ptr=arg(c,0);
    const auto result=(!(ptr&3) && cafe_sync::mapped(ptr,4)) ? ld32(ptr) : 0u;
    const bool legacy=((result>>27)&3u)==3;
    const auto module=(result>>20)&(legacy?127u:511u);
    const auto description=result & (legacy ? 0x3ffu : 0xfffffu);
    ret(c,1680000u+((result>>31) && module==27 ? description>>7 : 0u));
}
HLE(nsysnet, inet_ntop) {
    char text[16];
    const auto input=arg(c,1),output=arg(c,2);
    if(arg(c,0)!=2 || !cafe_sync::mapped(input,4)) {ret(c,0);return;}
    uint32_t ip=0;
    for(uint32_t i=0;i<4;i++)ip=(ip<<8)|ld8(input+i);
    const unsigned size=cafe_resolver::dotted(ip,text);
    if(size>arg(c,3) || !writable_buffer(output,size)) {ret(c,0);return;}
    std::memcpy(mem::ptr(output),text,size);
    ret(c,output);
}
