// SPDX-License-Identifier: MPL-2.0
// Exact WUT C++ entry points for the local guest services.
HLE(nn_dlp, CloseSessions__Q4_2nn3dlp4Cafe6ServerSFv) { ret(c, cafe_radio::dlp(c, cafe_radio::Dlp::Close)); }
HLE(nn_dlp, Finalize__Q4_2nn3dlp4Cafe6ServerSFv) { ret(c, cafe_radio::dlp(c, cafe_radio::Dlp::Finish)); }
HLE(nn_dlp, GetConnectingClients__Q4_2nn3dlp4Cafe6ServerSFPUsT1Us) { ret(c, cafe_radio::dlp(c, cafe_radio::Dlp::Clients)); }
HLE(nn_dlp, GetInternalState__Q4_2nn3dlp4Cafe13ServerPrivateSFPQ4_2nn3dlp4Cafe11ServerState) { ret(c, cafe_radio::dlp(c, cafe_radio::Dlp::State)); }
HLE(nn_dlp, GetState__Q4_2nn3dlp4Cafe6ServerSFPQ4_2nn3dlp4Cafe11ServerState) { ret(c, cafe_radio::dlp(c, cafe_radio::Dlp::State)); }
HLE(nn_dlp, Initialize__Q4_2nn3dlp4Cafe13ServerPrivateSFPbUcUiT2N23PQ4_2nn3cfg3CTR8UserName) { ret(c, cafe_radio::start(c, true, true)); }
HLE(nn_dlp, Initialize__Q4_2nn3dlp4Cafe13ServerPrivateSFUcUiT1N22PQ4_2nn3cfg3CTR8UserName) { ret(c, cafe_radio::start(c, false, true)); }
HLE(nn_dlp, Initialize__Q4_2nn3dlp4Cafe6ServerSFPbUcUiT2PQ4_2nn3cfg3CTR8UserName) { ret(c, cafe_radio::start(c, true, false)); }
HLE(nn_dlp, Initialize__Q4_2nn3dlp4Cafe6ServerSFUcUiT1PQ4_2nn3cfg3CTR8UserName) { ret(c, cafe_radio::start(c, false, false)); }
HLE(nn_dlp, OpenSessions__Q4_2nn3dlp4Cafe6ServerSFbUc) { ret(c, cafe_radio::dlp(c, cafe_radio::Dlp::Open)); }
HLE(nn_dlp, PollStateChange__Q4_2nn3dlp4Cafe6ServerSFUc) { ret(c, cafe_radio::dlp(c, cafe_radio::Dlp::Poll)); }
HLE(nn_uds, AllowToConnect__Q3_2nn3uds4CafeFv) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Allow)); }
HLE(nn_uds, AllowToSpectate__Q3_2nn3uds4CafeFv) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Spectate)); }
HLE(nn_uds, Attach__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptorUsUcUi) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Attach)); }
HLE(nn_uds, CreateEndpoint__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptor) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::NewEndpoint)); }
HLE(nn_uds, CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3T1) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Create)); }
HLE(nn_uds, CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3T1PCvT3) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::CreateData)); }
HLE(nn_uds, CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3bT1PCvT3) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::CreateDataFlag)); }
HLE(nn_uds, DestroyEndpoint__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptor) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::FreeEndpoint)); }
HLE(nn_uds, DestroyNetwork__Q3_2nn3uds4CafeFv) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Destroy)); }
HLE(nn_uds, DisallowToConnect__Q3_2nn3uds4CafeFb) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Deny)); }
HLE(nn_uds, Finalize__Q3_2nn3uds4CafeFv) { cafe_radio::finish(); }
HLE(nn_uds, GetApplicationDataFromBeacon__Q3_2nn3uds4CafeFPvPUiUi) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::ReadBeacon)); }
HLE(nn_uds, GetChannel__Q3_2nn3uds4CafeFPUc) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Channel)); }
HLE(nn_uds, GetConnectionStatus__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe16ConnectionStatus) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Status)); }
HLE(nn_uds, GetNodeInformation__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe15NodeInformationUs) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Node)); }
HLE(nn_uds, Initialize__Q3_2nn3uds4CafeFPvUi) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Init)); }
HLE(nn_uds, Initialize__Q3_2nn3uds4CafeFPvUiPQ4_2nn3cfg3CTR8UserName) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::InitNamed)); }
HLE(nn_uds, PollStateChange__Q3_2nn3uds4CafeFUc) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Poll)); }
HLE(nn_uds, ReceiveFrom__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPvPUiPUsUiUc) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::ReceiveFrom)); }
HLE(nn_uds, Receive__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPvPUiUiUc) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Receive)); }
HLE(nn_uds, SendTo__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPCvUiUsUcT5) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::Send)); }
HLE(nn_uds, SetApplicationDataToBeacon__Q3_2nn3uds4CafeFPCvUi) { ret(c, cafe_radio::radio(c, cafe_radio::Radio::WriteBeacon)); }
