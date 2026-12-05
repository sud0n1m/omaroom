// No-op adapters for the installed Linux SDK 7.1.5.4432, reviewed 2026-09-25.
// See docs/ARCHITECTURE.md. New SDK pure virtual methods intentionally fail compilation.
#pragma once
namespace zc::sdk_detail {
using namespace ZOOM_SDK_NAMESPACE;
struct AuthEvents : IAuthServiceEvent {
  void onAuthenticationReturn(AuthResult) override {}
  void onLoginReturnWithReason(LOGINSTATUS, IAccountInfo*, LoginFailReason) override {}
  void onLogout() override {}
  void onZoomIdentityExpired() override {}
  void onZoomAuthIdentityExpired() override {}
};
struct MeetingEvents : IMeetingServiceEvent {
  void onMeetingStatusChanged(MeetingStatus, int) override {}
  void onMeetingStatisticsWarningNotification(StatisticsWarningType) override {}
  void onMeetingParameterNotification(const MeetingParameter*) override {}
  void onSuspendParticipantsActivities() override {}
  void onAICompanionActiveChangeNotice(bool) override {}
  void onMeetingTopicChanged(const zchar_t*) override {}
  void onMeetingFullToWatchLiveStream(const zchar_t*) override {}
  void onUserNetworkStatusChanged(MeetingComponentType, ConnectionQuality, unsigned int, bool) override {}
};
struct ParticipantEvents : IMeetingParticipantsCtrlEvent {
  void onUserJoin(IList<unsigned int >*, const zchar_t*) override {}
  void onUserLeft(IList<unsigned int >*, const zchar_t*) override {}
  void onHostChangeNotification(unsigned int) override {}
  void onLowOrRaiseHandStatusChanged(bool, unsigned int) override {}
  void onUserNamesChanged(IList<unsigned int>*) override {}
  void onCoHostChangeNotification(unsigned int, bool) override {}
  void onInvalidReclaimHostkey() override {}
  void onAllHandsLowered() override {}
  void onLocalRecordingStatusChanged(unsigned int, RecordingStatus) override {}
  void onAllowParticipantsRenameNotification(bool) override {}
  void onAllowParticipantsUnmuteSelfNotification(bool) override {}
  void onAllowParticipantsStartVideoNotification(bool) override {}
  void onAllowParticipantsShareWhiteBoardNotification(bool) override {}
  void onRequestLocalRecordingPrivilegeChanged(LocalRecordingRequestPrivilegeStatus) override {}
  void onAllowParticipantsRequestCloudRecording(bool) override {}
  void onInMeetingUserAvatarPathUpdated(unsigned int) override {}
  void onParticipantProfilePictureStatusChange(bool) override {}
  void onFocusModeStateChanged(bool) override {}
  void onFocusModeShareTypeChanged(FocusModeShareType) override {}
  void onBotAuthorizerRelationChanged(unsigned int) override {}
  void onVirtualNameTagStatusChanged(bool, unsigned int) override {}
  void onVirtualNameTagRosterInfoUpdated(unsigned int) override {}
  void onGrantCoOwnerPrivilegeChanged(bool) override {}
};
struct AudioEvents : IMeetingAudioCtrlEvent {
  void onUserAudioStatusChange(IList<IUserAudioStatus* >*, const zchar_t*) override {}
  void onUserActiveAudioChange(IList<unsigned int >*) override {}
  void onHostRequestStartAudio(IRequestStartAudioHandler*) override {}
  void onJoin3rdPartyTelephonyAudio(const zchar_t*) override {}
  void onMuteOnEntryStatusChange(bool) override {}
};
struct VideoEvents : IMeetingVideoCtrlEvent {
  void onUserVideoStatusChange(unsigned int, VideoStatus) override {}
  void onSpotlightedUserListChangeNotification(IList<unsigned int >*) override {}
  void onHostRequestStartVideo(IRequestStartVideoHandler*) override {}
  void onActiveSpeakerVideoUserChanged(unsigned int) override {}
  void onActiveVideoUserChanged(unsigned int) override {}
  void onHostVideoOrderUpdated(IList<unsigned int >*) override {}
  void onLocalVideoOrderUpdated(IList<unsigned int >*) override {}
  void onFollowHostVideoOrderChanged(bool) override {}
  void onUserVideoQualityChanged(VideoConnectionQuality, unsigned int) override {}
  void onVideoAlphaChannelStatusChanged(bool) override {}
  void onCameraControlRequestReceived(unsigned int, CameraControlRequestType, ICameraControlRequestHandler*) override {}
  void onCameraControlRequestResult(unsigned int, CameraControlRequestResult) override {}
};
struct ShareEvents : IMeetingShareCtrlEvent {
  void onSharingStatus(ZoomSDKSharingSourceInfo) override {}
  void onFailedToStartShare() override {}
  void onLockShareStatus(bool) override {}
  void onShareContentNotification(ZoomSDKSharingSourceInfo) override {}
  void onMultiShareSwitchToSingleShareNeedConfirm(IShareSwitchMultiToSingleConfirmHandler*) override {}
  void onShareSettingTypeChangedNotification(ShareSettingType) override {}
  void onSharedVideoEnded() override {}
  void onVideoFileSharePlayError(ZoomSDKVideoFileSharePlayError) override {}
  void onOptimizingShareForVideoClipStatusChanged(ZoomSDKSharingSourceInfo) override {}
};
struct ChatEvents : IMeetingChatCtrlEvent {
  void onChatMsgNotification(IChatMsgInfo*, const zchar_t*) override {}
  void onChatStatusChangedNotification(ChatStatus*) override {}
  void onChatMsgDeleteNotification(const zchar_t*, SDKChatMessageDeleteType) override {}
  void onChatMessageEditNotification(IChatMsgInfo*) override {}
  void onShareMeetingChatStatusChanged(bool) override {}
  void onFileSendStart(ISDKFileSender*) override {}
  void onFileReceived(ISDKFileReceiver*) override {}
  void onFileTransferProgress(SDKFileTransferInfo*) override {}
};
struct RecordingEvents : IMeetingRecordingCtrlEvent {
  void onRecordingStatus(RecordingStatus) override {}
  void onCloudRecordingStatus(RecordingStatus) override {}
  void onRecordPrivilegeChanged(bool) override {}
  void onLocalRecordingPrivilegeRequestStatus(RequestLocalRecordingStatus) override {}
  void onRequestCloudRecordingResponse(RequestStartCloudRecordingStatus) override {}
  void onLocalRecordingPrivilegeRequested(IRequestLocalRecordingPrivilegeHandler*) override {}
  void onStartCloudRecordingRequested(IRequestStartCloudRecordingHandler*) override {}
  void onCloudRecordingStorageFull(time_t) override {}
  void onEnableAndStartSmartRecordingRequested(IRequestEnableAndStartSmartRecordingHandler*) override {}
  void onSmartRecordingEnableActionCallback(ISmartRecordingEnableActionHandler*) override {}
  void onTranscodingStatusChanged(TranscodingStatus, const zchar_t*) override {}
};
struct WaitingRoomEvents : IMeetingWaitingRoomEvent {
  void onWaitingRoomUserJoin(unsigned int) override {}
  void onWaitingRoomUserLeft(unsigned int) override {}
  void onWaitingRoomPresetAudioStatusChanged(bool) override {}
  void onWaitingRoomPresetVideoStatusChanged(bool) override {}
  void onCustomWaitingRoomDataUpdated(CustomWaitingRoomData&, IWaitingRoomDataDownloadHandler*) override {}
  void onWaitingRoomUserNameChanged(unsigned int, const zchar_t*) override {}
  void onWaitingRoomEntranceEnabled(bool) override {}
};
struct AIEvents : IMeetingAICompanionCtrlEvent {
  void onAICompanionFeatureTurnOffByParticipant(IAICompanionFeatureTurnOnAgainHandler*) override {}
  void onAICompanionFeatureSwitchRequested(IAICompanionFeatureSwitchHandler*) override {}
  void onAICompanionFeatureSwitchRequestResponse(bool, bool, bool) override {}
  void onAICompanionFeatureCanNotBeTurnedOff(IList<AICompanionFeature>*) override {}
  void onHostUnsupportedStopNotesRequest() override {}
};
struct SmartSummaryEvents : IMeetingAICompanionSmartSummaryHelperEvent {
  void onSmartSummaryStateNotSupported() override {}
  void onSmartSummaryStateSupportedButDisabled(IMeetingEnableSmartSummaryHandler*) override {}
  void onSmartSummaryStateEnabledButNotStarted(IMeetingStartSmartSummaryHandler*) override {}
  void onSmartSummaryStateStarted(IMeetingStopSmartSummaryHandler*) override {}
  void onFailedToStartSmartSummary(bool) override {}
  void onSmartSummaryEnableRequestReceived(IMeetingApproveEnableSmartSummaryHandler*) override {}
  void onSmartSummaryStartRequestReceived(IMeetingApproveStartSmartSummaryHandler*) override {}
  void onSmartSummaryEnableActionCallback(IMeetingEnableSmartSummaryActionHandler*) override {}
};
}
