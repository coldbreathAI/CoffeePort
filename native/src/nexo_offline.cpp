// Local offline adapter. Online community services are unavailable.
// Builds without a decoder report unsupported video rather than waiting for a callback.
#include "runtime.h"
HLE(nn_olv, Cancel__Q2_2nn3olvFv) { ret(c,0); }
HLE(nn_olv, DownloadCommunityDataList__Q2_2nn3olvFPQ3_2nn3olv23DownloadedCommunityDataPUiUiPCQ3_2nn3olv30DownloadCommunityDataListParam) { ret(c,0xA0000000u); }
HLE(nn_olv, DownloadPostDataList__Q2_2nn3olvFPQ3_2nn3olv19DownloadedTopicDataPQ3_2nn3olv18DownloadedPostDataPUiUiPCQ3_2nn3olv25DownloadPostDataListParam) { ret(c,0xA0000000u); }
HLE(nn_olv, GetAppData__Q3_2nn3olv18DownloadedDataBaseCFPUcPUiUi) { ret(c,0); }
HLE(nn_olv, GetAppData__Q3_2nn3olv23DownloadedCommunityDataCFPUcPUiUi) { ret(c,0); }
HLE(nn_olv, GetBodyMemo__Q3_2nn3olv18DownloadedDataBaseCFPUcPUiUi) { ret(c,0); }
HLE(nn_olv, GetBodyText__Q3_2nn3olv18DownloadedDataBaseCFPwUi) { ret(c,0); }
HLE(nn_olv, GetCommunityId__Q3_2nn3olv23DownloadedCommunityDataCFv) { ret(c,0); }
HLE(nn_olv, GetErrorCode__Q2_2nn3olvFRCQ2_2nn6Result) { ret(c,0); }
HLE(nn_olv, GetFeeling__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,0); }
HLE(nn_olv, GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,0); }
HLE(nn_olv, GetResultByPostApp__Q2_2nn3olvFv) { ret(c,0); }
HLE(nn_olv, PreloadPostApp__Q2_2nn3olvFv) { ret(c,0xA0000000u); }
HLE(nn_olv, SetAppData__Q3_2nn3olv15UploadParamBaseFPCUcUi) { ret(c,0); }
HLE(nn_olv, SetBodyTextMaxLength__Q3_2nn3olv28UploadPostDataByPostAppParamFUi) { ret(c,0); }
HLE(nn_olv, SetBodyText__Q3_2nn3olv15UploadParamBaseFPCw) { ret(c,0); }
HLE(nn_olv, SetCommunityDataMaxNum__Q3_2nn3olv30DownloadCommunityDataListParamFUi) { ret(c,0); }
HLE(nn_olv, SetCommunityId__Q3_2nn3olv19UploadPostDataParamFUi) { ret(c,0); }
HLE(nn_olv, SetCommunityId__Q3_2nn3olv25DownloadPostDataListParamFUi) { ret(c,0); }
HLE(nn_olv, SetFlags__Q3_2nn3olv25DownloadPostDataListParamFUi) { ret(c,0); }
HLE(nn_olv, SetFlags__Q3_2nn3olv30DownloadCommunityDataListParamFUi) { ret(c,0); }
HLE(nn_olv, SetLanguageId__Q3_2nn3olv25DownloadPostDataListParamFUc) { ret(c,0); }
HLE(nn_olv, SetPostDataMaxNum__Q3_2nn3olv25DownloadPostDataListParamFUi) { ret(c,0); }
HLE(nn_olv, SetSearchKey__Q3_2nn3olv15UploadParamBaseFPCwUc) { ret(c,0); }
HLE(nn_olv, SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCwUc) { ret(c,0); }
HLE(nn_olv, SetTopicTag__Q3_2nn3olv15UploadParamBaseFPCw) { ret(c,0); }
HLE(nn_olv, SetWork__Q3_2nn3olv15InitializeParamFPUcUi) { ret(c,0); }
HLE(nn_olv, UploadPostDataByPostApp__Q2_2nn3olvFPCQ3_2nn3olv28UploadPostDataByPostAppParam) { ret(c,0xA0000000u); }
HLE(nn_olv, __ct__Q3_2nn3olv15InitializeParamFv) { ret(c,arg(c,0)); }
HLE(nn_olv, __ct__Q3_2nn3olv19DownloadedTopicDataFv) { ret(c,arg(c,0)); }
HLE(nn_olv, __ct__Q3_2nn3olv23DownloadedCommunityDataFv) { ret(c,arg(c,0)); }
HLE(nn_olv, __ct__Q3_2nn3olv25DownloadPostDataListParamFv) { ret(c,arg(c,0)); }
HLE(nn_olv, __ct__Q3_2nn3olv28UploadPostDataByPostAppParamFv) { ret(c,arg(c,0)); }
HLE(nn_olv, __ct__Q3_2nn3olv30DownloadCommunityDataListParamFv) { ret(c,arg(c,0)); }
HLE(nn_olv, __dt__Q3_2nn3olv15UploadParamBaseFv) { ret(c,0); }
HLE(nn_olv, __dt__Q3_2nn3olv18DownloadedDataBaseFv) { ret(c,0); }
#ifdef NEXO_OPENH264
#include "nexo_avc.h"
#else
HLE(h264, H264DECBegin) { ret(c,0x01000000u); }
HLE(h264, H264DECCheckMemSegmentation) { ret(c,0x01000000u); }
HLE(h264, H264DECClose) { ret(c,0); }
HLE(h264, H264DECEnd) { ret(c,0); }
HLE(h264, H264DECExecute) { ret(c,0x01000000u); }
HLE(h264, H264DECGetImageSize) { ret(c,0x01000000u); }
HLE(h264, H264DECInitParam) { ret(c,0x01000000u); }
HLE(h264, H264DECMemoryRequirement) { ret(c,0x01000000u); }
HLE(h264, H264DECOpen) { ret(c,0x01000000u); }
HLE(h264, H264DECSetBitstream) { ret(c,0x01000000u); }
HLE(h264, H264DECSetParam_FPTR_OUTPUT) { ret(c,0x01000000u); }
HLE(h264, H264DECSetParam_OUTPUT_PER_FRAME) { ret(c,0x01000000u); }
HLE(h264, H264DECSetParam_USER_MEMORY) { ret(c,0x01000000u); }
#endif
