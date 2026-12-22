// SPDX-License-Identifier: MPL-2.0
// The virtual Pro Controller does not have MotionPlus, a Balance Board,
// an IR camera or Vitality Sensor hardware. Report those capabilities absent.
// Failure callbacks run on the calling guest CPU, never under an input lock.
namespace pad_config {
void missing_sensor(Cpu* c) {
    finish(c,arg(c,2),connected(arg(c,0)) ? -4 : -1);
}
} // namespace pad_config
HLE(padscore, WPADSetVSMInputSource) { pad_config::missing_sensor(c); }
HLE(padscore, WPADSetVSMLEDDrivePWMDuty) { pad_config::missing_sensor(c); }
HLE(padscore, WPADSetVSMPOT1State) { pad_config::missing_sensor(c); }
HLE(padscore, WPADSetVSMPOT2State) { pad_config::missing_sensor(c); }
HLE(padscore, WPADGetRadioSensitivity) { ret(c,0); }
HLE(padscore, WPADiHIDParser) {
    // Only physical Wii Remote report IDs 0x20 through 0x3f are parseable.
    // The emulated Pro channel never accepts raw HID injection.
    const auto data=arg(c,1);
    if (!cafe_sync::mapped(data,1) || ld8(data)<0x20 || ld8(data)>0x3f) {
        ret(c,-1);
        return;
    }
    ret(c,connected(arg(c,0)) ? -4 : -1);
}
HLE(padscore, WBCRead) { ret(c,-1); }
HLE(padscore, WBCGetTCWeight) { ret(c,-1); }
HLE(padscore, WBCGetTGCWeight) { ret(c,-1); }
HLE(padscore, WBCGetCalibrationStatus) { ret(c,0); }
HLE(padscore, WBCSetupCalibration) { ret(c,0); }
HLE(padscore, WBCGetABSWeight) { ret(c,0); }
