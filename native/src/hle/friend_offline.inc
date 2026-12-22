// SPDX-License-Identifier: MPL-2.0
// Explicit nn/fp/fp_cpp.h labels. See friend_session.inc for the guest ABI.
HLE(nn_fp, AcceptFriendRequestAsync__Q2_2nn2fpFULPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 2); }
HLE(nn_fp, AddBlackListAsync__Q2_2nn2fpFUiPCQ3_2nn2fp7GameKeyPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 2); }
HLE(nn_fp, AddBlackListAsync__Q2_2nn2fpFUiPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1); }
HLE(nn_fp, AddFriendAsync__Q2_2nn2fpFPCcPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1); }
HLE(nn_fp, AddFriendAsync__Q2_2nn2fpFUiPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1); }
HLE(nn_fp, AddFriendRequestAsync__Q2_2nn2fpFPCQ3_2nn2fp18RecentPlayRecordExPCwPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 2); }
HLE(nn_fp, AddFriendRequestAsync__Q2_2nn2fpFUiUcPCwT2T3PFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 5); }
HLE(nn_fp, AddFriendRequestNoTitleAsync__Q2_2nn2fpFUiUcPCwT2T3PFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 5); }
HLE(nn_fp, CancelFriendRequestAsync__Q2_2nn2fpFULPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 2); }
HLE(nn_fp, CheckSettingStatusAsync__Q2_2nn2fpFPUcPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1); }
HLE(nn_fp, DeleteFriendFlagsAsync__Q2_2nn2fpFPCUiUiT2PFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 3); }
HLE(nn_fp, DeleteFriendRequestAsync__Q2_2nn2fpFULPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 2); }
HLE(nn_fp, DenyFriendRequestAsync__Q2_2nn2fpFULPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 2); }
HLE(nn_fp, DetectNatPropertiesAsync__Q2_2nn2fpFPUcT1PUiPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 3); }
HLE(nn_fp, GetBasicInfoAsync__Q2_2nn2fpFPQ3_2nn2fp9BasicInfoPCUiUiPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 3); }
HLE(nn_fp, GetBlackListAccountId__Q2_2nn2fpFPA17_cPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetBlackListAdditionalTime__Q2_2nn2fpFPQ3_2nn2fp8DateTimePCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetBlackListEx__Q2_2nn2fpFPQ3_2nn2fp20BlackListedPrincipalPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendApprovalTime__Q2_2nn2fpFPQ3_2nn2fp8DateTimePCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendComment__Q2_2nn2fpFPQ3_2nn2fp7CommentPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendListEx__Q2_2nn2fpFPQ3_2nn2fp10FriendDataPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendMii__Q2_2nn2fpFP12FFLStoreDataPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendPlayingGame__Q2_2nn2fpFPQ3_2nn2fp7GameKeyPQ3_2nn2fp19GameModeDescriptionPCUiUi) { ret(c, cafe_friends::lookup(c, 3)); }
HLE(nn_fp, GetFriendPresenceEx__Q2_2nn2fpFPQ3_2nn2fp14FriendPresencePCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendPresence__Q2_2nn2fpFPQ3_2nn2fp14FriendPresencePCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendProfile__Q2_2nn2fpFPQ3_2nn2fp7ProfilePCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendRelationship__Q2_2nn2fpFPUcPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendRequestAccountId__Q2_2nn2fpFPA17_cPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendRequestListEx__Q2_2nn2fpFPQ3_2nn2fp13FriendRequestPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendRequestMessageId__Q2_2nn2fpFPULPCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendScreenName__Q2_2nn2fpFPA11_wPCUiUibPUc) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetFriendSortTime__Q2_2nn2fpFPQ3_2nn2fp8DateTimePCUiUi) { ret(c, cafe_friends::lookup(c, 2)); }
HLE(nn_fp, GetRequestBlockSettingAsync__Q2_2nn2fpFPUcPCUiUiPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 3); }
HLE(nn_fp, MarkFriendRequestsAsReceivedAsync__Q2_2nn2fpFPCULUiPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 2); }
HLE(nn_fp, RemoveBlackListAsync__Q2_2nn2fpFUiPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1); }
HLE(nn_fp, RemoveFriendAsync__Q2_2nn2fpFUiPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1); }
HLE(nn_fp, UpdateMiiAsync__Q2_2nn2fpFPC12FFLStoreDataPCwPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 2); }
HLE(nn_fp, UpdateMiiAsync__Q2_2nn2fpFPC12FFLStoreDataPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c, 1); }
