/* Clean-room offline stubs for Xbox Live / XHV / content __stdcall APIs. */
#include <xtl.h>

extern "C" {

static HRESULT const k_offline = (HRESULT)0x80151000L;

extern GUID const _xhv_inactive_mode  = { 0 };
extern GUID const _xhv_loopback_mode  = { 1 };
extern GUID const _xhv_voicechat_mode = { 2 };
extern GUID const _xhv_voicemail_mode = { 3 };

HRESULT __stdcall XFindFirstContent(DWORD a0, DWORD a1, DWORD a2) { SetLastError(ERROR_FILE_NOT_FOUND); return (HRESULT)INVALID_HANDLE_VALUE; }
HRESULT __stdcall XFindNextContent(DWORD a0, DWORD a1) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
HRESULT __stdcall XHVEngineCreate(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XHVEngine_DoWork(DWORD a0) { return k_offline; }
HRESULT __stdcall XHVEngine_EnableProcessingMode(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XHVEngine_GetLocalTalkerStatus(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XHVEngine_GetRemoteTalkers(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XHVEngine_IsTalking(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XHVEngine_RegisterLocalTalker(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XHVEngine_RegisterRemoteTalker(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XHVEngine_Release(DWORD a0) { return 0; }
HRESULT __stdcall XHVEngine_SetCallbackInterface(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XHVEngine_SetMaxPlaybackStreamsCount(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XHVEngine_SetMixBinMapping(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XHVEngine_SetMixBinVolumes(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XHVEngine_SetPlaybackPriority(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XHVEngine_SetProcessingMode(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XHVEngine_SetVoiceMask(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XHVEngine_SubmitIncomingVoicePacket(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XHVEngine_UnregisterLocalTalker(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XHVEngine_UnregisterRemoteTalker(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XHVEngine_VoiceMailPlay(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XHVEngine_VoiceMailRecord(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XHVEngine_VoiceMailStop(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XNetTsAddrToInAddr(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineArbitrationCreateRoundID(DWORD a0) { return k_offline; }
HRESULT __stdcall XOnlineArbitrationExtendRound(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineArbitrationRegister(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineArbitrationReport(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6) { return k_offline; }
HRESULT __stdcall XOnlineFeedbackSend(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7) { return k_offline; }
HRESULT __stdcall XOnlineFriendsAnswerGameInvite(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineFriendsAnswerRequest(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineFriendsEnumerate(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineFriendsEnumerateFinish(DWORD a0) { return k_offline; }
HRESULT __stdcall XOnlineFriendsGetAcceptedGameInvite(DWORD a0) { return k_offline; }
HRESULT __stdcall XOnlineFriendsGetLatest(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineFriendsGetTitleName(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineFriendsJoinGame(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XOnlineFriendsRemove(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XOnlineFriendsRequestByNameEx(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineFriendsRequestEx(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6) { return k_offline; }
HRESULT __stdcall XOnlineFriendsRevokeGameInvite(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineFriendsStartup(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XOnlineGameInviteAnswer(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineGameInviteSend(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8) { return k_offline; }
HRESULT __stdcall XOnlineMatchSearch(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6) { return k_offline; }
HRESULT __stdcall XOnlineMatchSearchGetResults(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineMatchSearchParse(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineMatchSearchResultsLen(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineMatchSessionCreate(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7) { return k_offline; }
HRESULT __stdcall XOnlineMatchSessionDelete(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineMatchSessionFindFromID(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineMatchSessionGetInfo(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineMatchSessionUpdate(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9) { return k_offline; }
HRESULT __stdcall XOnlineMessageCreate(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7) { return k_offline; }
HRESULT __stdcall XOnlineMessageDelete(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineMessageDestroy(DWORD a0) { return 0; }
HRESULT __stdcall XOnlineMessageDetails(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineMessageDetailsGetResultsProperty(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineMessageDownloadAttachmentToMemory(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineMessageDownloadAttachmentToMemoryGetResults(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineMessageEnumerate(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineMessageSend(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineMessageSetProperty(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineMutelistAdd(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineMutelistGet(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineMutelistRemove(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineMutelistStartup(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XOnlinePresenceAdd(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlinePresenceClear(DWORD a0) { return k_offline; }
HRESULT __stdcall XOnlinePresenceGetLatest(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlinePresenceInit(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlinePresenceSubmit(DWORD a0) { return k_offline; }
HRESULT __stdcall XOnlineQuerySearch(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9) { return k_offline; }
HRESULT __stdcall XOnlineQuerySearchGetResults(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineSaveLogonState(DWORD a0) { return k_offline; }
HRESULT __stdcall XOnlineStatLeaderEnumerate(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7) { return k_offline; }
HRESULT __stdcall XOnlineStatLeaderEnumerateGetResults(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8) { return k_offline; }
HRESULT __stdcall XOnlineStatRead(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineStatReadGetResult(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineStatReset(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineStatWrite(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineStatWriteGetResult(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineStorageCreateServerPath(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7) { return k_offline; }
HRESULT __stdcall XOnlineStorageDownload(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6) { return k_offline; }
HRESULT __stdcall XOnlineStorageDownloadToMemory(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7) { return k_offline; }
HRESULT __stdcall XOnlineStorageDownloadToMemoryGetResults(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineStorageGetProgress(DWORD a0, DWORD a1, DWORD a2, DWORD a3) { return k_offline; }
HRESULT __stdcall XOnlineStorageUploadByServerPath(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8) { return k_offline; }
HRESULT __stdcall XOnlineStorageUploadFromMemory(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9) { return k_offline; }
HRESULT __stdcall XOnlineStringVerify(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineStringVerifyGetResults(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineTeamCreate(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineTeamCreateGetResults(DWORD a0, DWORD a1) { return k_offline; }
HRESULT __stdcall XOnlineTeamDelete(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineTeamEnumerateByUserXUID(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5) { return k_offline; }
HRESULT __stdcall XOnlineTeamEnumerateGetResults(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineTeamGetDetails(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineTeamMemberAnswerRecruit(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6) { return k_offline; }
HRESULT __stdcall XOnlineTeamMemberGetDetails(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4) { return k_offline; }
HRESULT __stdcall XOnlineTeamMemberRecruit(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9, DWORD a10) { return k_offline; }
HRESULT __stdcall XOnlineTeamMemberRecruitByName(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8) { return k_offline; }
HRESULT __stdcall XOnlineTeamMemberRemove(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8) { return k_offline; }
HRESULT __stdcall XOnlineTeamMemberSetProperties(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9) { return k_offline; }
HRESULT __stdcall XOnlineTeamMembersEnumerate(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6) { return k_offline; }
HRESULT __stdcall XOnlineTeamMembersEnumerateGetResults(DWORD a0, DWORD a1, DWORD a2) { return k_offline; }
HRESULT __stdcall XOnlineTeamSetProperties(DWORD a0, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6) { return k_offline; }
HRESULT __stdcall XSetNicknameW(DWORD a0, DWORD a1) { return k_offline; }

} // extern "C"
