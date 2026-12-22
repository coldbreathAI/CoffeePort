// SPDX-License-Identifier: MPL-2.0
// Explicit nn/fp/fp_cpp.h labels. See friend_session.inc for the guest ABI.
HLE(nn_fp, ClearLedEvent__Q2_2nn2fpFv) { ret(c, cafe_friends::led(c,cafe_friends::Led::Clear)); }
HLE(nn_fp, FinalizeAdmin__Q2_2nn2fpFv) { ret(c, cafe_friends::administration(false)); }
HLE(nn_fp, GetBlackList__Q2_2nn2fpFPUiT1UiT3) { empty_friend_list(c); }
HLE(nn_fp, GetFriendRequestList__Q2_2nn2fpFPUiT1UiT3) { empty_friend_list(c); }
HLE(nn_fp, GetLastLedEvent__Q2_2nn2fpFPUiT1) { ret(c, cafe_friends::led(c,cafe_friends::Led::Get)); }
HLE(nn_fp, GetMyComment__Q2_2nn2fpFPQ3_2nn2fp7Comment) { ret(c, cafe_friends::get(c,cafe_friends::profile.comment)); }
HLE(nn_fp, GetMyPlayingGame__Q2_2nn2fpFPQ3_2nn2fp7GameKey) { ret(c, cafe_friends::get(c,cafe_friends::profile.game)); }
HLE(nn_fp, GetMyPreference__Q2_2nn2fpFPQ3_2nn2fp10Preference) { ret(c, cafe_friends::get(c,cafe_friends::profile.preference)); }
HLE(nn_fp, GetMyPresence__Q2_2nn2fpFPQ3_2nn2fp10MyPresence) { ret(c, cafe_friends::get(c,cafe_friends::profile.presence)); }
HLE(nn_fp, InitializeAdmin__Q2_2nn2fpFv) { ret(c, cafe_friends::administration(true)); }
HLE(nn_fp, IsInitializedAdmin__Q2_2nn2fpFv) { ret(c, cafe_friends::registered()); }
HLE(nn_fp, IsPreferenceValid__Q2_2nn2fpFv) { ret(c, cafe_friends::validPreference()); }
HLE(nn_fp, SetLedEventMask__Q2_2nn2fpFUi) { ret(c, cafe_friends::led(c,cafe_friends::Led::Set)); }
HLE(nn_fp, SetNotificationHandler__Q2_2nn2fpFUiPFQ3_2nn2fp16NotificationTypeUiPv_vPv) { ret(c, cafe_friends::handler(c)); }
HLE(nn_fp, UpdateCommentAsync__Q2_2nn2fpFPCwPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1, cafe_friends::Change::Comment); }
HLE(nn_fp, UpdateGameModeEx__Q2_2nn2fpFPCQ3_2nn2fp8GameModePCw) { ret(c, cafe_friends::updateMode(c,false)); }
HLE(nn_fp, UpdateGameModeForOverlayApplication__Q2_2nn2fpFPCQ3_2nn2fp8GameModePCw) { ret(c, cafe_friends::updateMode(c,true)); }
HLE(nn_fp, UpdateGameMode__Q2_2nn2fpFPCQ3_2nn2fp8GameModePCw) { ret(c, cafe_friends::updateMode(c,false)); }
HLE(nn_fp, UpdateGameMode__Q2_2nn2fpFPCQ3_2nn2fp8GameModePCwUi) { ret(c, cafe_friends::updateMode(c,false)); }
HLE(nn_fp, UpdatePlayingGame__Q2_2nn2fpFPCQ3_2nn2fp7GameKeyUi) { ret(c, cafe_friends::updateGame(c,false)); }
HLE(nn_fp, UpdatePlayingOverlayApplication__Q2_2nn2fpFPCQ3_2nn2fp7GameKeyUi) { ret(c, cafe_friends::updateGame(c,true)); }
HLE(nn_fp, UpdatePreferenceAsync__Q2_2nn2fpFPCQ3_2nn2fp10PreferencePFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1, cafe_friends::Change::Preference); }
