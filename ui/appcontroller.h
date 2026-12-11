#pragma once
#include "participantmodel.h"

#include "roampresence.h"
#include "stayawake.h"
#include <memory>
#include "eventlog.h"
#include "startup.h"
#include "filetasks.h"
#include "framehub.h"
#include "meetinglist.h"
#include "zc/client.h"
#include "zc/join_plan.h"
#include "zc/oauth.h"

#include <QObject>
#include <QTimer>
#include <QElapsedTimer>
#include "speakerpriority.h"
#include "zc/video_budget.h"
#include <QSet>
#include <QVariantList>
#include <QVariantMap>

#include <memory>
#include <atomic>
#include <chrono>

class QQuickWindow;

class AppController final : public QObject,
                            public zc::ClientEvents,
                            public zc::FrameSink {
  Q_OBJECT
  Q_PROPERTY(QString graphicsBackend READ graphicsBackend WRITE setGraphicsBackend NOTIFY graphicsBackendChanged)
  Q_PROPERTY(bool graphicsRestartRequired READ graphicsRestartRequired NOTIFY graphicsBackendChanged)
  Q_PROPERTY(QString noiseStatus READ noiseStatus NOTIFY mediaSettingsChanged)
  Q_PROPERTY(bool joinLinksImmediately READ joinLinksImmediately WRITE setJoinLinksImmediately NOTIFY joinLinksImmediatelyChanged)
  Q_PROPERTY(bool tellRoam READ tellRoam WRITE setTellRoam NOTIFY tellRoamChanged)
  Q_PROPERTY(bool stayAwakeInCalls READ stayAwakeInCalls WRITE setStayAwakeInCalls NOTIFY stayAwakeInCallsChanged)
  Q_PROPERTY(bool linkConnecting READ linkConnecting NOTIFY meetingStateChanged)
  Q_PROPERTY(QVariantMap mediaSettings READ mediaSettings NOTIFY mediaSettingsChanged)
  Q_PROPERTY(bool audioOnly READ audioOnly WRITE setAudioOnly NOTIFY audioOnlyChanged)
  Q_PROPERTY(QString meetingState READ meetingState NOTIFY meetingStateChanged)
  Q_PROPERTY(QString stateDetail READ stateDetail NOTIFY meetingStateChanged)
  Q_PROPERTY(bool meetingVisible READ meetingVisible NOTIFY meetingStateChanged)
  Q_PROPERTY(QString meetingNotice READ meetingNotice NOTIFY meetingStateChanged)
  Q_PROPERTY(QString recoveryBanner READ recoveryBanner NOTIFY meetingStateChanged)
  Q_PROPERTY(QString meetingAction READ meetingAction NOTIFY meetingStateChanged)
  Q_PROPERTY(bool canRetry READ canRetry NOTIFY meetingStateChanged)
  Q_PROPERTY(bool inMeeting READ inMeeting NOTIFY meetingStateChanged)
  Q_PROPERTY(bool backendAvailable READ backendAvailable NOTIFY meetingStateChanged)
  Q_PROPERTY(QVariantList waitingRoom READ waitingRoom NOTIFY waitingRoomChanged)
  Q_PROPERTY(bool autoAdmit READ autoAdmit WRITE setAutoAdmit NOTIFY autoAdmitChanged)
  Q_PROPERTY(QVariantList participants READ participants NOTIFY participantsChanged)
  Q_PROPERTY(QAbstractItemModel* participantModel READ participantModel CONSTANT)
  Q_PROPERTY(QVariantList chatMessages READ chatMessages NOTIFY chatMessagesChanged)
  Q_PROPERTY(int chatUnread READ chatUnread NOTIFY chatUnreadChanged)
  Q_PROPERTY(bool chatVisible READ chatVisible WRITE setChatVisible NOTIFY chatVisibleChanged)
  Q_PROPERTY(uint activeSpeaker READ activeSpeaker NOTIFY activeSpeakerChanged)
  Q_PROPERTY(uint shareUser READ shareUser NOTIFY participantsChanged)
  Q_PROPERTY(uint selfUser READ selfUser NOTIFY participantsChanged)
  Q_PROPERTY(bool selfSharing READ selfSharing NOTIFY sharingChanged)
  Q_PROPERTY(bool selfViewCollapsed READ selfViewCollapsed WRITE setSelfViewCollapsed NOTIFY selfViewCollapsedChanged)
  Q_PROPERTY(QString gallerySelfView READ gallerySelfView WRITE setGallerySelfView NOTIFY gallerySelfViewChanged)
  Q_PROPERTY(uint speakerStageUser READ speakerStageUser NOTIFY activeSpeakerChanged)
  Q_PROPERTY(QString selfSharePreview READ selfSharePreview WRITE setSelfSharePreview NOTIFY selfSharePreviewChanged)
  Q_PROPERTY(QString shareFilmstripPosition READ shareFilmstripPosition WRITE setShareFilmstripPosition NOTIFY shareFilmstripPositionChanged)
  Q_PROPERTY(int sdkSendLevel READ sdkSendLevel NOTIFY audioTxChanged)
  Q_PROPERTY(bool sdkSelfMuted READ sdkSelfMuted NOTIFY audioTxChanged)
  Q_PROPERTY(QString audioJoinType READ audioJoinType NOTIFY audioTxChanged)
  Q_PROPERTY(QString audioTxVerdict READ audioTxVerdict NOTIFY audioTxChanged)
  Q_PROPERTY(bool audioTxWarning READ audioTxWarning NOTIFY audioTxChanged)
  Q_PROPERTY(int sdkMicTestLevel READ sdkMicTestLevel NOTIFY audioTxChanged)
  Q_PROPERTY(bool micMuted READ micMuted NOTIFY micMutedChanged)
  Q_PROPERTY(QString cameraError READ cameraError NOTIFY cameraErrorChanged)
  Q_PROPERTY(QVariantList cameras READ cameras NOTIFY camerasChanged)
  Q_PROPERTY(bool videoOn READ videoOn NOTIFY videoOnChanged)
  Q_PROPERTY(bool sharing READ sharing NOTIFY sharingChanged)
  Q_PROPERTY(QString shareChipSummary READ shareChipSummary NOTIFY shareSoundChanged)
  Q_PROPERTY(bool shareSoundSelected READ shareSoundSelected NOTIFY shareSoundChanged)
  Q_PROPERTY(bool shareSoundActive READ shareSoundActive NOTIFY shareSoundChanged)
  Q_PROPERTY(bool shareSoundError READ shareSoundError NOTIFY shareSoundChanged)
  Q_PROPERTY(bool shareSoundReady READ shareSoundReady NOTIFY shareSoundChanged)
  Q_PROPERTY(bool shareSoundThroughMic READ shareSoundThroughMic NOTIFY shareSoundChanged)
  Q_PROPERTY(bool shareSheetOpen READ shareSheetOpen NOTIFY shareSheetChanged)
  Q_PROPERTY(bool sharePicture READ sharePicture NOTIFY shareSheetChanged)
  Q_PROPERTY(QVariantList shareAudioApps READ shareAudioApps NOTIFY shareSoundChanged)
  Q_PROPERTY(QString shareSummary READ shareSummary NOTIFY shareSoundChanged)
  Q_PROPERTY(QString shareSoundNote READ shareSoundNote NOTIFY shareSoundChanged)
  Q_PROPERTY(float shareSoundLeft READ shareSoundLeft NOTIFY shareSoundChanged)
  Q_PROPERTY(float shareSoundRight READ shareSoundRight NOTIFY shareSoundChanged)
  Q_PROPERTY(float shareSoundGain READ shareSoundGain NOTIFY shareSoundChanged)
  Q_PROPERTY(bool shareCanStart READ shareCanStart NOTIFY shareSoundChanged)
  Q_PROPERTY(bool sharePickerOpen READ sharePickerOpen NOTIFY sharingChanged)
  Q_PROPERTY(QString shareNote READ shareNote NOTIFY sharingChanged)
  Q_PROPERTY(bool aiCompanionOn READ aiCompanionOn NOTIFY aiCompanionChanged)
  Q_PROPERTY(QString aiCompanionStatus READ aiCompanionStatus NOTIFY aiCompanionChanged)
  Q_PROPERTY(QString aiCompanionLabel READ aiCompanionLabel NOTIFY aiCompanionChanged)
  Q_PROPERTY(QString aiCompanionHint READ aiCompanionHint NOTIFY aiCompanionChanged)
  // What A / the AI status button does next: "A: stop summary" or "A: start summary".
  Q_PROPERTY(QString aiCompanionAction READ aiCompanionAction NOTIFY aiCompanionChanged)
  Q_PROPERTY(QString aiDetail READ aiDetail NOTIFY aiCompanionChanged)
  Q_PROPERTY(QVariantList microphones READ microphones NOTIFY audioDevicesChanged)
  Q_PROPERTY(QVariantList speakers READ speakers NOTIFY audioDevicesChanged)
  Q_PROPERTY(QString selectedMicrophone READ selectedMicrophone NOTIFY audioDevicesChanged)
  Q_PROPERTY(QString selectedSpeaker READ selectedSpeaker NOTIFY audioDevicesChanged)
  Q_PROPERTY(QStringList hiddenSpeakers READ hiddenSpeakers NOTIFY audioDevicesChanged)
  Q_PROPERTY(QString audioDeviceStatus READ audioDeviceStatus NOTIFY audioDevicesChanged)
  Q_PROPERTY(QString preferredMicrophoneName READ preferredMicrophoneName NOTIFY audioDevicesChanged)
  Q_PROPERTY(QString preferredSpeakerName READ preferredSpeakerName NOTIFY audioDevicesChanged)
  Q_PROPERTY(QString microphoneMismatch READ microphoneMismatch NOTIFY audioDevicesChanged)
  Q_PROPERTY(bool speakerTestActive READ speakerTestActive NOTIFY speakerTestChanged)
  Q_PROPERTY(QString speakerTestError READ speakerTestError NOTIFY speakerTestChanged)
  Q_PROPERTY(QString deviceNoticeText READ deviceNoticeText NOTIFY deviceNoticeChanged)
  Q_PROPERTY(QString deviceNoticeAction READ deviceNoticeAction NOTIFY deviceNoticeChanged)
  Q_PROPERTY(QString deviceNoticeKey READ deviceNoticeKey NOTIFY deviceNoticeChanged)
  Q_PROPERTY(QString deviceNoticeTone READ deviceNoticeTone NOTIFY deviceNoticeChanged)
  Q_PROPERTY(QString videoPermissionState READ videoPermissionState NOTIFY videoPermissionChanged)
  Q_PROPERTY(QString videoPermissionDetail READ videoPermissionDetail NOTIFY videoPermissionChanged)
  // Remote video waits on a permission the user can (re)request, any role.
  Q_PROPERTY(bool videoPermissionRetry READ videoPermissionRetry NOTIFY videoPermissionChanged)
  Q_PROPERTY(bool localIsHost READ localIsHost NOTIFY participantsChanged)
  Q_PROPERTY(QString tokenNotice READ tokenNotice NOTIFY authChanged)
  Q_PROPERTY(QString authState READ authState NOTIFY authChanged)
  Q_PROPERTY(QString signedInName READ signedInName NOTIFY authChanged)
  Q_PROPERTY(QString authDetail READ authDetail NOTIFY authChanged)
  Q_PROPERTY(QString meetingOwnership READ meetingOwnership NOTIFY ownershipChanged)
  Q_PROPERTY(bool ownershipChecking READ ownershipChecking NOTIFY ownershipChanged)
  // Set when the meeting is on another Zoom account, which the SDK refuses.
  Q_PROPERTY(QString browserJoinUrl READ browserJoinUrl NOTIFY browserJoinUrlChanged)

  Q_PROPERTY(QVariantMap audioLevels READ audioLevels NOTIFY audioLevelsChanged)
  Q_PROPERTY(QVariantMap audioPeaks READ audioPeaks NOTIFY audioLevelsChanged)
  // Binding dependency for audioLevelOf/audioPeakOf (value unused): an O(1)
  // per-tile lookup instead of copying the whole map into JS in every tile.
  Q_PROPERTY(int audioLevelsRevision READ audioLevelsRevision NOTIFY audioLevelsChanged)
  Q_PROPERTY(bool selfAudioClipping READ selfAudioClipping NOTIFY audioLevelsChanged)
  Q_PROPERTY(float selfAudioPeak READ selfAudioPeak NOTIFY audioLevelsChanged)
  Q_PROPERTY(float selfAudioLevel READ selfAudioLevel NOTIFY audioLevelsChanged)
  // Self camera health for the docked self view: Off, Starting, Live, Slow, Stalled.
  Q_PROPERTY(QString selfVideoState READ selfVideoState NOTIFY selfVideoChanged)
  Q_PROPERTY(int selfVideoFps READ selfVideoFps NOTIFY selfVideoChanged)
  Q_PROPERTY(QSize selfVideoSize READ selfVideoSize NOTIFY selfVideoChanged)
  Q_PROPERTY(QString meetingId READ meetingId NOTIFY meetingLinkChanged)
  Q_PROPERTY(QString meetingPasscode READ meetingPasscode NOTIFY meetingLinkChanged)
  Q_PROPERTY(QString meetingJoinUrl READ meetingJoinUrl NOTIFY meetingLinkChanged)
  Q_PROPERTY(QVariantList upcomingMeetings READ upcomingMeetings NOTIFY meetingsChanged)
  Q_PROPERTY(bool meetingsExpanded READ meetingsExpanded WRITE setMeetingsExpanded NOTIFY meetingsChanged)
  Q_PROPERTY(bool hasMoreMeetings READ hasMoreMeetings NOTIFY meetingsChanged)
  Q_PROPERTY(bool meetingsUpdating READ meetingsUpdating NOTIFY meetingsChanged)
  Q_PROPERTY(bool meetingsBusy READ meetingsBusy NOTIFY meetingsChanged)
  Q_PROPERTY(bool needsReconsent READ needsReconsent NOTIFY meetingsChanged)
  Q_PROPERTY(QString meetingsDetail READ meetingsDetail NOTIFY meetingsChanged)
  Q_PROPERTY(QString personalMeetingId READ personalMeetingId NOTIFY meetingsChanged)

 public:
  QVariantMap audioPeaks() const { return audioPeaks_; }
  bool selfAudioClipping() const { return selfAudioClipping_; }
  float selfAudioPeak() const { return selfAudioPeak_; }
  void on_microphone_levels(zc::UserId id, float rms, float peak, float heldPeakDbfs) override;
  void on_audio_levels(zc::UserId id, float rms, float peak) override;
  QVariantMap audioLevels() const { return audioLevels_; }
  float selfAudioLevel() const { return selfAudioLevel_; }
  void on_audio_level(zc::UserId id, float level) override;
  QString meetingId() const { return QString::fromStdString(joinParams_.meeting_number); }
  QString meetingPasscode() const { return meetingPasscode_; }
  QString meetingJoinUrl() const;
  Q_INVOKABLE bool copyMeetingLink();
  QVariantList upcomingMeetings() const { return omaroom::meetingList(meetings_, QDateTime::currentDateTime(), meetingsExpanded_); }
  bool meetingsExpanded() const { return meetingsExpanded_; }
  void setMeetingsExpanded(bool expanded) {
    if (meetingsExpanded_ == expanded) return;
    meetingsExpanded_ = expanded;
    emit meetingsChanged();
  }
  bool hasMoreMeetings() const { return omaroom::meetingList(meetings_, QDateTime::currentDateTime(), true).size() > 5; }
  bool meetingsUpdating() const { return identityLoading_ || meetingsBusy_; }
  bool meetingsBusy() const { return meetingsBusy_; }
  bool needsReconsent() const { return needsReconsent_; }
  QString meetingsDetail() const { return meetingsDetail_; }
  QString personalMeetingId() const { return personalMeetingId_; }
  Q_INVOKABLE void refreshMeetings();
  Q_INVOKABLE void startListedMeeting(const QString& id, const QString& name, bool muted, bool videoOff);
  Q_INVOKABLE void startPersonalMeeting(const QString& name, bool muted, bool videoOff);
  Q_INVOKABLE void startInstantMeeting(const QString& name, bool muted, bool videoOff);
  explicit AppController(bool useFake, QObject* parent = nullptr, std::shared_ptr<zc::OAuthClient> oauth = {}, bool deferBackgroundStartup = false, std::shared_ptr<AppStartup> startup = {});
  ~AppController() override;
  void startBackgroundServices();

  QString tokenNotice() const { return tokenNotice_; }
  Q_INVOKABLE void maintainToken();
  QString meetingState() const;
  bool meetingVisible() const { return inMeeting() || state_ == zc::MeetingState::Reconnecting; }
  QString meetingNotice() const { return meetingNotice_; }
  void on_sdk_status(int status, int result) override;
  void on_meeting_notice(const std::string& message) override;
  void on_sign_in_required() override;
  QString recoveryBanner() const;
  QString meetingAction() const;
  bool canRetry() const { return action_ == zc::MeetingAction::Retry && !retryParams_.meeting_number.empty() && (state_ == zc::MeetingState::Failed || state_ == zc::MeetingState::Ended); }
  Q_INVOKABLE void retryMeeting();
  Q_INVOKABLE void backToJoin();
  void on_meeting_action(zc::MeetingAction action) override;
  QString stateDetail() const { return stateDetail_; }
  bool inMeeting() const { return state_ == zc::MeetingState::InMeeting; }
  bool backendAvailable() const { return client_ != nullptr; }
  QVariantList waitingRoom() const { return waitingRoom_; }
  bool autoAdmit() const { return autoAdmit_; }
  void setAutoAdmit(bool on);
  Q_INVOKABLE void admit(uint id);
  Q_INVOKABLE void admitAll();
  QAbstractItemModel* participantModel() { return &participantModel_; }
  QVariantList participants() const { return participants_; }
  QVariantList chatMessages() const { return chatMessages_; }
  int chatUnread() const { return chatUnread_; }
  bool chatVisible() const { return chatVisible_; }
  void setChatVisible(bool visible);
  uint activeSpeaker() const { return activeSpeaker_; }
  uint speakerStageUser() const;
  bool selfViewCollapsed() const { return selfViewCollapsed_; }
  void setSelfViewCollapsed(bool collapsed);
  QString gallerySelfView() const { return gallerySelfView_; }
  void setGallerySelfView(const QString& mode);
  uint shareUser() const; // Remote only.
  uint selfUser() const { return selfId_.load(); }
  bool selfSharing() const { return sharePicture_ && (shareState_ == zc::ShareState::Capturing || shareState_ == zc::ShareState::Sending); }
  QString selfSharePreview() const { return selfSharePreview_; }
  void setSelfSharePreview(const QString& mode);
  QString shareFilmstripPosition() const { return shareFilmstripPosition_; }
  void setShareFilmstripPosition(const QString& position);
  int sdkSendLevel() const { return txSample_.sdk_level; }
  bool sdkSelfMuted() const { return txSample_.sdk_muted; }
  QString audioJoinType() const { return QString::fromLatin1(zc::audio_join_name(txSample_.join)); }
  QString audioTxVerdict() const { return QString::fromLatin1(zc::audio_tx_name(txSample_.verdict)); }
  bool audioTxWarning() const { return inMeeting() && txWarning_ && !txDismissed_; }
  int sdkMicTestLevel() const { return sdkMicTestLevel_; }
  void on_audio_tx(const zc::AudioTxSample& sample) override;
  void on_sdk_mic_test(int level, bool available) override;
  Q_INVOKABLE void reconnectAudio() { if (client_) client_->reconnect_audio(); }
  Q_INVOKABLE void dismissAudioTx() { txDismissed_=true; emit audioTxChanged(); }
  Q_INVOKABLE void setSdkMicTest(bool enabled) { if (client_) client_->set_sdk_mic_test(enabled); }
  bool micMuted() const { return micMuted_; }
  QString cameraError() const { return cameraError_; }
  QVariantList cameras() const { return cameras_; }
  Q_INVOKABLE void selectCamera(const QString& id);
  void on_audio_devices() override;
  void on_cameras(const std::vector<zc::CameraDevice>& cameras) override;
  bool videoOn() const { return videoOn_; }
  QString selfVideoState() const { return selfVideoState_; }
  int selfVideoFps() const { return selfVideoFps_; }
  QSize selfVideoSize() const { return selfVideoSize_; }
  bool sharing() const { return shareState_ != zc::ShareState::Idle; }
  bool sharePickerOpen() const { return shareState_ == zc::ShareState::PickerOpen; }
  bool shareSoundSelected() const { return !shareSoundKeys_.isEmpty(); }
  bool shareSoundActive() const { return shareSoundSelected() || shareSoundState_.retained_mic || !shareSoundState_.error.empty(); }
  bool shareSoundError() const { return !shareSoundState_.error.empty(); }
  bool shareSoundReady() const { return shareSoundState_.sending && !shareSoundError(); }
  bool shareSoundThroughMic() const { return client_?client_->share_sound_through_mic():true; }
  bool shareSheetOpen() const { return shareSheetOpen_; }
  bool sharePicture() const { return sharePicture_; }
  QVariantList shareAudioApps() const;
  QString shareSummary() const;
  QString shareChipSummary() const;
  QString shareSoundNote() const { return shareSoundNote_; }
  float shareSoundLeft() const { return shareSoundState_.left; }
  float shareSoundRight() const { return shareSoundState_.right; }
  float shareSoundGain() const { return shareSoundGain_; }
  bool shareCanStart() const { return sharePicture_ || !shareSoundKeys_.isEmpty(); }
  QString shareNote() const { return shareNote_; }
  bool aiCompanionOn() const { return aiCompanionOn_; }
  QString aiCompanionStatus() const { return aiCompanionStatus_; }
  QString aiCompanionLabel() const { return aiCompanionLabel_; }
  QString aiCompanionHint() const { return aiCompanionHint_; }
  QString aiCompanionAction() const {
    return aiCompanionOn_ ? QStringLiteral("A: stop summary") : QStringLiteral("A: start summary");
  }
  QString aiDetail() const { return aiDetail_; }
  QVariantList microphones() const { return microphones_; }
  QVariantList speakers() const { return speakers_; }
  QString selectedMicrophone() const { return selectedMicrophone_; }
  QString selectedSpeaker() const { return selectedSpeaker_; }
  QStringList hiddenSpeakers() const { return hiddenSpeakers_; }
  // starting (no SDK lists yet), ready, noMicrophones, unavailable (no backend).
  QString audioDeviceStatus() const;
  // Cleaned names of the remembered devices (shown while lists are starting).
  QString preferredMicrophoneName() const;
  QString preferredSpeakerName() const;
  QString microphoneMismatch() const { return microphoneMismatch_; }
  bool speakerTestActive() const { return speakerTestActive_; }
  QString speakerTestError() const { return speakerTestError_; }
  QString deviceNoticeText() const { return notice_.text; }
  QString deviceNoticeAction() const { return notice_.action; }
  QString deviceNoticeKey() const { return notice_.key; }
  QString deviceNoticeTone() const { return notice_.tone; }
  Q_INVOKABLE void testSpeaker();
  Q_INVOKABLE void stopSpeakerTest();
  Q_INVOKABLE void acceptDeviceNotice();
  Q_INVOKABLE void dismissDeviceNotice();
  void on_speaker_test(bool playing, const std::string& error) override;
  QString videoPermissionState() const { return videoPermissionState_; }
  QString videoPermissionDetail() const { return videoPermissionDetail_; }
  bool videoPermissionRetry() const;
  bool localIsHost() const { return localIsHost_; }
  QString authState() const { return authState_; }
  QString signedInName() const { return signedInName_; }
  QString authDetail() const { return authDetail_; }
  QString meetingOwnership() const { return meetingOwnership_; }
  bool ownershipChecking() const { return ownershipChecking_; }
  QString browserJoinUrl() const { return browserJoinUrl_; }

  QString graphicsBackend() const { return graphicsBackend_; }
  bool graphicsRestartRequired() const { return graphicsBackend_ != startupGraphicsBackend_; }
  void setGraphicsBackend(const QString& value);
  QString noiseStatus() const { return noiseStatus_; }
  void on_noise_suppression(int requested, int actual, int offResult) override;
  QVariantMap mediaSettings() const { return mediaSettings_; }
  Q_INVOKABLE void setMediaSetting(const QString& key, int value);
  void applyMediaSettings();
  bool audioOnly() const { return audioOnly_; }
  void setAudioOnly(bool enabled);
  void setVideoSuspended(bool suspended, const QString& reason = QStringLiteral("not-exposed"), const QString& context = {});
  bool videoSuspended() const { return videoSuspended_; }
  void applyShareDemands();
  void setVideoDemand(QObject* owner, uint user, const QSize& pixels, bool largeSelf = false);
  void removeVideoDemand(QObject* owner);
  void setFrameDemand(QObject* owner, uint user, int kind, const QSize& pixels);
  void removeFrameDemand(QObject* owner);

  // Markers must have static lifetime: the watchdog reads them off-thread.
  void markGuiActivity(const char* activity) { guiActivity_.store(activity); }
  std::atomic<const char*>& guiActivityMarker() { return guiActivity_; }
  const char* lastGuiActivity() const { return guiActivity_.load(); }
  void logTelemetry(const QString& tag, const QString& text) { log_.write(tag,text); }
  QStringList streamTelemetry(double seconds) { return frames_.telemetry(seconds); }
  FrameHub::Statistics frameStatistics() const { return frames_.statistics(); }
  bool pendingFrame(zc::UserId user, zc::StreamKind kind) const { return frames_.pending(user,kind); }
  void framesSwapped() { frames_.swapped(); }
  int audioLevelsRevision() const { return 0; }
  Q_INVOKABLE double audioLevelOf(uint id, int /*revision*/ = 0) const { return audioLevels_.value(QString::number(id)).toDouble(); }
  Q_INVOKABLE double audioPeakOf(uint id, int /*revision*/ = 0) const { return audioPeaks_.value(QString::number(id)).toDouble(); }
  // Presentation clock. Video items show new frames only on ticks of a grid
  // that is a whole number of display refreshes long (2 at 60 Hz, 4 at 120 Hz
  // for 30 fps video), so many unsynchronised streams share one rendered frame
  // per tick instead of forcing a render every vsync. 0 restores per-vsync.
  void setDisplayRefreshRate(double hz);
  double presentationPeriodMs() const { return presentPeriodNs_/1e6; }
  // Video item asks to be woken on the next tick (pending, not yet due frame).
  void presentLater(zc::UserId user, zc::StreamKind kind);
  // Register the window whose swaps drive the presentation pump (idempotent).
  void watchVideoWindow(QQuickWindow* window);
  void frameUploaded(zc::UserId user, zc::StreamKind kind, quint64 sequence, double cpuMs) { frames_.uploaded(user,kind,sequence,cpuMs); }
  bool takeFrame(zc::UserId user, zc::StreamKind kind, quint64 after,
                 VideoFrame* frame, bool* missing = nullptr) const;

  Q_INVOKABLE void join(const QString& meetingNumber, const QString& passcode,
                        const QString& displayName, bool startMuted,
                        bool startVideoOff);
  Q_INVOKABLE void leave();
  Q_INVOKABLE void toggleMic();
  Q_INVOKABLE void toggleVideo();
  Q_INVOKABLE void toggleShare();
  Q_INVOKABLE void cancelShare();
  Q_INVOKABLE void closeShareSheet();
  Q_INVOKABLE void confirmShare();
  Q_INVOKABLE void chooseSharePicture(bool picture);
  Q_INVOKABLE void toggleShareSound(const QString& key);
  Q_INVOKABLE void setShareSoundGain(float db);
  Q_INVOKABLE void toggleHand();
  Q_INVOKABLE void sendChat(const QString& text);
  Q_INVOKABLE void enableAiCompanion();
  Q_INVOKABLE void disableAiCompanion();
  Q_INVOKABLE void toggleAiCompanion();
  Q_INVOKABLE void selectMicrophone(const QString& id);
  Q_INVOKABLE void selectSpeaker(const QString& id);
  Q_INVOKABLE QVariantMap parseMeetingInput(const QString& input) const;
  Q_INVOKABLE void requestVideoPermission();
  Q_INVOKABLE void signIn();
  Q_INVOKABLE void checkMeetingOwnership(const QString& meetingInput);

  bool joinLinksImmediately() const { return joinLinksImmediately_; }
  bool tellRoam() const { return tellRoam_; }
  void setTellRoam(bool enabled);
  bool stayAwakeInCalls() const { return stayAwakeInCalls_; }
  void setStayAwakeInCalls(bool enabled);
  void setJoinLinksImmediately(bool enabled);
  bool linkConnecting() const { return linkConnecting_; }
  void launchLink(const QString& input);
  Q_INVOKABLE void cancelLinkJoin();
  void on_phase(const std::string& phase) override;
  void windowFirstFrame();
  void qtAppCreated(omaroom::PhaseStamp stamp) { qtCreated_ = stamp; if (!startup_ || startup_->loaded) log_.phase(QStringLiteral("Qt app created"), stamp); }
  Q_INVOKABLE void meetingsListShown(QQuickWindow* window);
  void on_state(zc::MeetingState state, const std::string& detail) override;
  void on_participants(const std::vector<zc::Participant>& all) override;
  void on_waiting_room(const std::vector<zc::WaitingRoomUser>& users) override;
  void on_audio_connected(bool connected) override;
  void on_active_speaker(zc::UserId id) override;
  void on_chat(const zc::ChatMessage& message) override;
  void on_ai_companion(bool on, const std::string& detail) override;
  void on_error(const std::string& what) override;
  void on_audio_apps(const std::vector<zc::AudioApp>& apps) override;
  void on_share_audio_state(const zc::ShareAudioState& state) override;
  void on_share_state(zc::ShareState state, const std::string& note) override;
  void on_diagnostic(const std::string& detail) override;
  void on_raw_recording_permission(bool granted,
                                   bool recordingStarted) override;
  void on_video_capacity_limited(zc::UserId id) override;
  void on_frame(zc::UserId user, zc::StreamKind kind,
                const zc::Frame& frame) override;
  void on_stream_end(zc::UserId user, zc::StreamKind kind) override;

 signals:
  void joinLinksImmediatelyChanged();
  void mediaSettingsChanged();
  void graphicsBackendChanged();
  void audioOnlyChanged();
  void tellRoamChanged();
  void stayAwakeInCallsChanged();
  void audioLevelsChanged();
  void meetingLinkChanged();
  void linkCopied();
  void meetingsChanged();
  void meetingStateChanged();
  void participantsChanged();
  void waitingRoomChanged();
  void autoAdmitChanged();
  void chatMessagesChanged();
  void chatUnreadChanged();
  void chatVisibleChanged();
  void selfViewCollapsedChanged();
  void gallerySelfViewChanged();
  void activeSpeakerChanged();
  void micMutedChanged();
  void audioTxChanged();
  void videoOnChanged();
  void selfVideoChanged();
  void camerasChanged();
  void cameraErrorChanged();
  void sharingChanged();
  void selfSharePreviewChanged();
  void shareFilmstripPositionChanged();
  void shareSheetChanged();
  void shareSoundChanged();
  void aiCompanionChanged();
  void audioDevicesChanged();
  void speakerTestChanged();
  void deviceNoticeChanged();
  void videoPermissionChanged();
  void authChanged();
  void ownershipChanged();
  void browserJoinUrlChanged();
  void frameReady(uint user, int kind);
  void framesReset();

 private:
  static QString stateName(zc::MeetingState state);
  static QString videoPermissionName(zc::VideoPermissionState state);
  static QString videoPermissionDescription(zc::VideoPermissionState state);
  static QVariantMap parsedMeetingInput(const QString& input);
  void setInlineError(const QString& detail);
  void setBrowserJoinUrl(const QString& url);
  void refreshAudioDevices();
  void refreshIdentity(bool authorizeFirst);
  void applyInitialMedia();
  void resetMeeting();
  void enterMeeting(zc::JoinRoute route, const std::string& zak);
  void retryAsOwnerJoin(const QString& failure);

  QVariantMap audioLevels_, audioPeaks_;
  void queueAudioLevels(zc::UserId id, float level, float peak, bool clipping);
  bool selfAudioClipping_ = false;
  float selfAudioPeak_ = 0;
  QHash<zc::UserId, qint64> audioLevelTimes_;
  float selfAudioLevel_ = 0;
  qint64 selfAudioLevelTime_ = 0;
  bool audioLevelsDirty_ = false;
  QTimer levelTimer_;
  QString meetingJoinUrl_, meetingPasscode_;
  std::vector<omaroom::MeetingEntry> meetings_;
  bool meetingsExpanded_ = false;
  bool meetingsFramePending_ = false;
  QString personalMeetingId_, personalMeetingUrl_, meetingsDetail_, createdMeetingId_;
  bool meetingsBusy_ = false, needsReconsent_ = false, identityLoading_ = false, creatingMeeting_ = false;
  unsigned meetingsGeneration_ = 0;
  std::unique_ptr<FileTasks> fileTasks_;
  void saveSetting(const QString& key, const QVariant& value);
  void fileTask(std::function<void()> task);
  std::shared_ptr<AppStartup> startup_;
  std::shared_ptr<EventLog> logOwner_;
  std::atomic<const char*> guiActivity_{"startup"};
  EventLog& log_;  // before client_: SDK callbacks write to it
  void finishStartup(bool deferBackgroundStartup);
  std::unique_ptr<zc::Client> client_;
  FrameHub frames_;
  QTimer frameNotifyTimer_;
  // Presentation clock time base: monotonic and never invalid (an
  // invalidated QElapsedTimer here once broke the grid after every resume).
  static qint64 presentClockNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  QSet<quint64> pendingFrameSignals_;
  std::atomic<bool> arrivalPosted_{false};
  qint64 presentPeriodNs_ = 0, presentEpochNs_ = -1, lastPresentTickNs_ = -1;
  int presentFps_ = 30;  // Tick-rate ceiling; ticks drop to the sources' rate.
  double displayHz_ = 60, sourceFps_ = 0;
  int slowerVotes_ = 0;
  qint64 lastRateCheckNs_ = -1;
  void applyPresentationPeriod();
  qint64 presentationPeriodFor(double sourceFps) const;
  void updateSourceRate();
  bool levelsDeferred_ = false;
  QSet<QQuickWindow*> videoWindows_;
  QMultiHash<quint64, QObject*> frameTargets_;  // stream key -> visible video items
  int presentationDelayMs();
  void schedulePresentation();
  void presentTick();
  void dispatchFrame(quint64 key);
  struct VideoDemand { uint user; QSize pixels; bool largeSelf; };
  QHash<QObject*, VideoDemand> videoDemands_;
  struct FrameDemand { quint64 key; QSize pixels; };
  QHash<QObject*,FrameDemand> frameDemands_;
  void applyFrameDemands();
  QHash<zc::UserId, uint32_t> videoSubscriptions_;
  QTimer subscriptionTimer_, demandBatchTimer_;
  QHash<zc::UserId, uint32_t> pendingVideoSubscriptions_;
  QHash<zc::UserId, uint32_t> desiredVideoClasses() const;
  void applyVideoDemands();
  QSet<zc::UserId> shareSubscriptions_;
  std::atomic<unsigned> eventGeneration_{0};
  QString graphicsBackend_ = "vulkan", startupGraphicsBackend_ = "vulkan";
  QVariantMap mediaSettings_;
  QString noiseStatus_ = QStringLiteral("Noise suppression: waiting for SDK read-back");
  std::atomic<bool> audioOnly_{false};
  bool tellRoam_ = true;
  omaroom::RoamPresence roam_;
  void updateRoamPresence();
  void updateStayAwake();
  bool stayAwakeInCalls_ = true;
  std::unique_ptr<omaroom::StayAwake> stayAwake_;
  QString lastRoamError_;
  QElapsedTimer pauseClock_;
  QString pauseReason_;
  std::atomic<bool> videoSuspended_{false};
  std::atomic<bool> framesEnabled_{true};
  bool meetingEventsEnabled_ = true;
  std::atomic<zc::UserId> selfId_{0};
  std::atomic<bool> remoteFrameSeen_{false}, selfFrameSeen_{false};
  // Written by SDK frame callbacks, read once a second by updateSelfVideo().
  std::atomic<quint32> selfVideoFrames_{0}, selfVideoWidth_{0}, selfVideoHeight_{0};
  std::atomic<qint64> selfVideoLastMs_{0};
  QTimer selfVideoTimer_;
  qint64 selfVideoOnSinceMs_ = 0, selfVideoTickMs_ = 0;
  QString selfVideoState_ = QStringLiteral("Off");
  int selfVideoFps_ = 0;
  QSize selfVideoSize_;
  void updateSelfVideo();
  zc::MeetingState state_ = zc::MeetingState::Idle;
  QString stateDetail_;
  QString meetingNotice_;
  zc::MeetingAction action_ = zc::MeetingAction::Wait;
  QElapsedTimer reconnectElapsed_;
  zc::JoinParams retryParams_;
  zc::JoinRoute retryRoute_ = zc::JoinRoute::Join;
  ParticipantModel participantModel_;
  QVariantList participants_;
  QVariantList waitingRoom_;
  bool autoAdmit_ = true;
  QVariantList chatMessages_;
  int chatUnread_ = 0;
  bool chatVisible_ = false;
  uint activeSpeaker_ = 0, lastOtherSpeaker_ = 0;
  SpeakerPriority budgetSpeaker_;  // see speakerpriority.h
  QTimer speakerPromoteTimer_;
  zc::VideoCapacity videoCapacity_;  // learned from SDK refusals
  QTimer videoCapacityTimer_;        // grows the budget back while lowered
  QElapsedTimer speakerClock_;
  bool selfViewCollapsed_ = false;
  QString gallerySelfView_ = QStringLiteral("small");
  zc::AudioTxSample txSample_;
  bool txWarning_=false, txDismissed_=false;
  int sdkMicTestLevel_=-1;
  bool micMuted_ = true;
  bool videoOn_ = false;
  QVariantList cameras_;
  QString cameraError_;
  bool shareSheetOpen_=false, sharePicture_=true;
  std::vector<zc::AudioApp> shareApps_;
  QStringList shareSoundKeys_;
  QMap<QString,QString> shareSoundNames_;
  float shareSoundGain_=0;
  QString shareSoundNote_;
  zc::ShareAudioState shareSoundState_;
  zc::ShareState shareState_ = zc::ShareState::Idle;
  QString shareNote_;
  QString selfSharePreview_ = QStringLiteral("thumbnail");
  QString shareFilmstripPosition_ = QStringLiteral("top");
  bool aiCompanionOn_ = false;
  QString aiCompanionStatus_ = QStringLiteral("Off");
  QString aiCompanionLabel_ = QStringLiteral("AI off");
  QString aiCompanionHint_;
  QString aiDetail_ = QStringLiteral("Not enabled");
  QVariantList microphones_;
  QVariantList speakers_;
  QString selectedMicrophone_;
  QString selectedSpeaker_;
  QStringList hiddenSpeakers_;
  std::vector<zc::AudioDevice> lastMics_, lastSpeakers_;
  QString preferredMic_, preferredMicName_, preferredSpeaker_, preferredSpeakerName_;
  QString microphoneMismatch_;
  bool speakerTestActive_ = false;
  QString speakerTestError_;
  struct DeviceNotice { QString text, action, key, tone, id; bool microphone = true; } notice_;
  void setDeviceNotice(DeviceNotice notice);
  void noticeDeviceChange(bool microphone, const std::vector<zc::AudioDevice>& before, const std::vector<zc::AudioDevice>& after);
  QVariantList deviceRows(const std::vector<zc::AudioDevice>& devices, bool microphone, QStringList* hidden) const;
  QString videoPermissionState_ = QStringLiteral("Unavailable");
  QString videoPermissionDetail_ = QStringLiteral("Video permission is checked after joining.");
  QString videoPermissionReason_;  // client's reason for Unavailable, if known
  bool localIsHost_ = false;
  std::shared_ptr<zc::OAuthClient> oauth_;
  bool useFake_ = false;
  omaroom::PhaseStamp qtCreated_{-1, 0}, linkParsed_{-1, 0}, firstWindowFrame_{-1, 0};
  bool backgroundRequested_ = false;
  bool startupFinished_ = false;
  bool sdkReady_ = false;
  bool sdkStarting_ = true;
  bool meetingSubmitted_ = false;
  bool routePending_ = false;
  zc::JoinRoute pendingRoute_ = zc::JoinRoute::Join;
  std::string pendingZak_;
  bool backgroundStarted_ = false;
  bool joinLinksImmediately_ = true;
  bool linkLaunch_ = false;
  bool linkConnecting_ = false;
  QString pendingLink_;
  void tryLinkJoin();
  QString authState_ = QStringLiteral("Signed out");
  QString signedInName_;
  QString authDetail_;
  QString tokenNotice_;
  bool tokenRefreshBusy_ = false;
  QString meetingOwnership_;
  QString ownershipMeetingId_;
  bool meetingOwned_ = false;
  bool ownershipChecking_ = false;
  QString browserJoinUrl_;
  QString joinBrowserUrl_;  // Offered if this join fails with code 63.
  unsigned authGeneration_ = 0;
  unsigned ownershipGeneration_ = 0;
  zc::JoinParams joinParams_;
  zc::JoinRoute joinRoute_ = zc::JoinRoute::Join;
  bool ownerRetried_ = false;
  bool reachedMeeting_ = false;
  bool initialMediaPending_ = false;
  bool audioConnected_ = false;
  unsigned joinGeneration_ = 0;
  QString selfRole_;
};
