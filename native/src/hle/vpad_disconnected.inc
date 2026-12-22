// SPDX-License-Identifier: MPL-2.0
// No physical TV remote or magnetic field data.
HLE(vpad, VPADGetTVMenuStatus) { ret(c,0); }
HLE(vpad, VPADSetTVMenuInvalid) {
    std::lock_guard lock(coffee_vpad::mutex);
    if (!arg(c,0)) coffee_vpad::gamepad[0].tv_disabled=bool(arg(c,1));
}
HLE(vpad, VPADStartGyroMagRevise) {
    std::lock_guard lock(coffee_vpad::mutex);
    if (!arg(c,0)) coffee_vpad::gamepad[0].magnetic_requested=true;
}
HLE(vpad, VPADStopGyroMagRevise) {
    std::lock_guard lock(coffee_vpad::mutex);
    if (!arg(c,0)) coffee_vpad::gamepad[0].magnetic_requested=false;
}
HLE(vpad, VPADIsStartedGyroMagRevise) {
    std::lock_guard lock(coffee_vpad::mutex);
    // Negative when stopped. Without a physical magnetometer its weight stays zero.
    c->f[1].ps0=!arg(c,0) && coffee_vpad::gamepad[0].magnetic_requested ? 0. : -1.;
}
