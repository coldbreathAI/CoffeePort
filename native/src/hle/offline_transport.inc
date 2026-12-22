// SPDX-License-Identifier: MPL-2.0
// These entry points share socketlasterr with the base socket API. A
// disconnected session never borrows a descriptor from the host process.
HLE(nsysnet, mw_socket) { no_socket(c); }
HLE(nsysnet, recvfrom_ex) { no_socket(c); }
HLE(nsysnet, recvfrom_multi) { no_socket(c); }
HLE(nsysnet, sendto_multi) { no_socket(c); }
HLE(nsysnet, sendto_multi_ex) { no_socket(c); }
HLE(nsysnet, getpeername) { no_socket(c); }
HLE(nsysnet, get_socket_rm_fd) { no_socket(c); }
HLE(nsysnet, getsocklibopt) { no_socket(c); }
HLE(nsysnet, setsocklibopt) { no_socket(c); }
HLE(nlibcurl, mw_curl_easy_init) { ret(c,0); }
// No valid easy handle can be issued in this profile. Preserve the libcurl
// distinction between a null argument and an uninitialized handle.
HLE(nlibcurl, curl_easy_perform) { ret(c,arg(c,0) ? 2 : 43); }
HLE(nn_act, GetHostServerSettings__Q2_2nn3actFPcT1Uc) {
    const auto first=arg(c,0),second=arg(c,1);
    // Only the terminator is part of each empty C string. Validate both
    // destinations before writing anything, even for a disconnected account.
    if(writable_buffer(first,1) && writable_buffer(second,1)){
        st8(first,0);st8(second,0);
    }
    ret(c,unavailable);
}
