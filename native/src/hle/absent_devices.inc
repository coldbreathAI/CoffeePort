// SPDX-License-Identifier: MPL-2.0
// Device adapters. No USB handles or physical station are offered. Reject
// requests inline, before borrowing a buffer or scheduling a completion.
HLE(avm, AVMEnableCEC) { ret(c,0); } // no HDMI-CEC controller
HLE(avm, AVMDisableCEC) { ret(c,0); }
HLE(vpadbase, VPADBASEClearIRCEvent) { ret(c,0); }
HLE(vpadbase, VPADBASEGetIRCStatus) { ret(c,0); }
HLE(nn_hpad, BETA_DEBUG_GET_QUEUE_SIZE) { ret(c,arg(c,0)<2 ? 0 : failed); }
HLE(nn_hpad, HPADControlMotor) { ret(c,failed); }
HLE(nn_hpad, HPADRecalibrate) { ret(c,failed); }
HLE(nn_hpad, HPADResetDevice) { ret(c,failed); }
HLE(nn_ccr, CCRSysGetPairingState) { ret(c,2); } // no physical receiver
HLE(nsyshid, HIDGetDescriptor) { ret(c,failed); }
HLE(nsyshid, HIDGetIdle) { ret(c,failed); }
HLE(nsyshid, HIDGetProtocol) { ret(c,failed); }
HLE(nsyshid, HIDGetReport) { ret(c,failed); }
HLE(nsyshid, HIDRead) { ret(c,failed); }
HLE(nsyshid, HIDSetDescriptor) { ret(c,failed); }
HLE(nsyshid, HIDSetIdle) { ret(c,failed); }
HLE(nsyshid, HIDSetProtocol) { ret(c,failed); }
HLE(nsyshid, HIDSetReport) { ret(c,failed); }
HLE(nsyshid, HIDWrite) { ret(c,failed); }
HLE(nn_ccr, CCRSysGetPincode) { ret(c,failed); }
HLE(nn_ccr, CCRSysInvalidatePairing) { ret(c,failed); }
HLE(nn_ccr, CCRSysStartPairing) { ret(c,failed); }
HLE(nn_ccr, CCRSysStopPairing) { ret(c,failed); }
HLE(nn_ccr, CCRSysDRCFWUpdate) { ret(c,failed); }
HLE(nn_ccr, __CCRSysDRCFWUpdate) { ret(c,failed); }
HLE(nsysccr, CCRCDCCommand) { ret(c,failed); }
HLE(nsysccr, CCRCDCGetFWInfo) { ret(c,failed); }
HLE(nsysccr, CCRCDCGetMacAddress) { ret(c,failed); }
HLE(nsysccr, CCRCDCPerIrdaControl) { ret(c,failed); }
HLE(nsysccr, CCRCDCPerNfcControl) { ret(c,failed); }
HLE(nsysccr, CCRCDCSetStationId) { ret(c,failed); }
HLE(nsysccr, CCRCDCSoftwareAbort) { ret(c,failed); }
HLE(nsysccr, CCRCDCSoftwareActivate) { ret(c,failed); }
HLE(nsysccr, CCRCDCSoftwareExtUpdate) { ret(c,failed); }
HLE(nsysccr, CCRCDCSoftwareGetExtId) { ret(c,failed); }
HLE(nsysccr, CCRCDCSoftwareGetVersion) { ret(c,failed); }
HLE(nsysccr, CCRCDCSoftwareLangActivate) { ret(c,failed); }
HLE(nsysccr, CCRCDCSoftwareLangUpdate) { ret(c,failed); }
HLE(nsysccr, CCRCDCSoftwareUpdate) { ret(c,failed); }
HLE(nsysccr, CCRCDCSysDrcDisplayMessage) { ret(c,failed); }
HLE(nsysccr, CCRCDCSysGetInfo) { ret(c,failed); }
HLE(nsysccr, CCRCDCWowlWakeDrc) { ret(c,failed); }
HLE(nsysccr, CCRCDCWpsStart) { ret(c,failed); }
HLE(nsysccr, CCRCDCWpsStartEx) { ret(c,failed); }
HLE(nsysccr, CCRCDCWpsStatus) { ret(c,failed); }
HLE(nsysccr, CCRCDCWpsStop) { ret(c,failed); }
HLE(nsysccr, CCRHIDGetBufferedData) { ret(c,failed); }
HLE(nsysccr, CCRHIDGetData) { ret(c,failed); }
HLE(nsysccr, CCRHIDStart) { ret(c,failed); }
HLE(nsysccr, CCRHIDStop) { ret(c,failed); }
