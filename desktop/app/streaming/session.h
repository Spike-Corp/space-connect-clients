#pragma once

#include <QSemaphore>
#include <QWindow>
#include <QMutex>
#include <QPointer>

#include <Limelight.h>
#include <opus_multistream.h>
#include "settings/streamingpreferences.h"
#include "input/input.h"
#include "video/decoder.h"
#include "audio/renderers/renderer.h"
#include "video/overlaymanager.h"
#include "backend/micforwarder.h"
#include "backend/connectioncancel.h"
#include "streammenustate.h"

class LauncherApi;
class StreamGuestController;

class SupportedVideoFormatList : public QList<int>
{
public:
    operator int() const
    {
        int value = 0;

        for (const int & v : *this) {
            value |= v;
        }

        return value;
    }

    void
    removeByMask(int mask)
    {
        int i = 0;
        while (i < this->length()) {
            if (this->value(i) & mask) {
                this->removeAt(i);
            }
            else {
                i++;
            }
        }
    }

    void
    deprioritizeByMask(int mask)
    {
        QList<int> deprioritizedList;

        int i = 0;
        while (i < this->length()) {
            if (this->value(i) & mask) {
                deprioritizedList.append(this->takeAt(i));
            }
            else {
                i++;
            }
        }

        this->append(std::move(deprioritizedList));
    }

    int maskByServerCodecModes(int serverCodecModes)
    {
        int mask = 0;

        const QMap<int, int> mapping = {
            {SCM_H264, VIDEO_FORMAT_H264},
            {SCM_H264_HIGH8_444, VIDEO_FORMAT_H264_HIGH8_444},
            {SCM_HEVC, VIDEO_FORMAT_H265},
            {SCM_HEVC_MAIN10, VIDEO_FORMAT_H265_MAIN10},
            {SCM_HEVC_REXT8_444, VIDEO_FORMAT_H265_REXT8_444},
            {SCM_HEVC_REXT10_444, VIDEO_FORMAT_H265_REXT10_444},
            {SCM_AV1_MAIN8, VIDEO_FORMAT_AV1_MAIN8},
            {SCM_AV1_MAIN10, VIDEO_FORMAT_AV1_MAIN10},
            {SCM_AV1_HIGH8_444, VIDEO_FORMAT_AV1_HIGH8_444},
            {SCM_AV1_HIGH10_444, VIDEO_FORMAT_AV1_HIGH10_444},
        };

        for (QMap<int, int>::const_iterator it = mapping.cbegin(); it != mapping.cend(); ++it) {
            if (serverCodecModes & it.key()) {
                mask |= it.value();
                serverCodecModes &= ~it.key();
            }
        }

        // Make sure nobody forgets to update this for new SCM values
        SDL_assert(serverCodecModes == 0);

        int val = *this;
        return val & mask;
    }
};

class Session : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject* streamGuests READ streamGuests NOTIFY streamMenuChanged)
    Q_PROPERTY(QRect streamMenuBounds READ streamMenuBounds NOTIFY streamMenuChanged)
    Q_PROPERTY(bool streamMenuVisible READ streamMenuVisible NOTIFY streamMenuChanged)
    Q_PROPERTY(bool streamMenuOpen READ streamMenuOpen NOTIFY streamMenuChanged)
    Q_PROPERTY(bool streamGuestMenuHidden READ streamGuestMenuHidden NOTIFY streamMenuChanged)
    Q_PROPERTY(QVariantList streamKeyCombos READ streamKeyCombos CONSTANT)
    Q_PROPERTY(int streamWindowMode READ streamWindowMode NOTIFY streamMenuChanged)
    Q_PROPERTY(bool exclusiveFullscreenAvailable READ exclusiveFullscreenAvailable CONSTANT)
    Q_PROPERTY(bool cmdAsCtrl READ cmdAsCtrl NOTIFY streamMenuChanged)
    Q_PROPERTY(QVariantList customKeys READ customKeys NOTIFY streamMenuChanged)
    Q_PROPERTY(bool quitAppAvailable READ quitAppAvailable CONSTANT)

    friend class SdlInputHandler;
    friend class DeferredSessionCleanupTask;
    friend class AsyncConnectionStartThread;
    friend class ExecThread;

public:
    explicit Session(NvComputer* computer, NvApp& app, StreamingPreferences *preferences = nullptr);
    Session(std::shared_ptr<NvComputer> computer, NvApp& app, bool freshlyPaired = false, bool preferVirtualDisplay = false);

    // NB: This may not get destroyed for a long time! Don't put any cleanup here.
    // Use Session::exec() or DeferredSessionCleanupTask instead.
    virtual ~Session() {};

    Q_INVOKABLE void exec(QWindow* qtWindow);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void completeReveal(bool activate = true);
    void notifyFirstVideoFrame();
    void initializeStreamControls(LauncherApi* launcher, quint64 account);
    QObject* streamGuests() const;
    QRect streamMenuBounds() const { return m_StreamMenuBounds; }
    bool streamMenuVisible() const { return m_StreamMenuVisible; }
    bool streamMenuOpen() const { return m_StreamMenuOpen; }
    // True for every session (owner or guest) on window systems that can place
    // the side menu over the stream. The guests section inside is owner-only.
    bool streamMenuAvailable() const { return m_StreamMenuAllowed.load(); }
    // User-settable override (persisted preference, toggled live by the in-stream
    // hotkey) that hides the guest side-menu and its edge button regardless of the
    // automatic m_StreamMenuAllowed logic.
    bool streamGuestMenuHidden() const { return m_Preferences && m_Preferences->hideStreamGuestMenu; }
    Q_INVOKABLE void toggleStreamMenu();
    Q_INVOKABLE void closeStreamMenu(bool restoreCapture);
    Q_INVOKABLE void setStreamMenuFocused(bool focused);
    QVariantList streamKeyCombos() const;
    int streamWindowMode() const { return m_StreamWindowMode; }
    static bool exclusiveFullscreenAvailable();
    bool cmdAsCtrl() const;
    // Side-menu actions; all of them run on the SDL loop.
    Q_INVOKABLE void sendStreamKeyCombo(int index);
    Q_INVOKABLE void setStreamWindowMode(int mode);
    Q_INVOKABLE void setCmdAsCtrl(bool enabled);
    Q_INVOKABLE void quitStream();
    // Leaves and also quits the app on the host, reusing Moonlight's "quit app
    // after stream" routine. Not offered for managed desktops (which skip it).
    Q_INVOKABLE void quitStreamAndApp();
    bool quitAppAvailable() const { return !m_ManagedDesktop; }
    // "Minhas teclas" (stored in StreamingPreferences, same API as there).
    QVariantList customKeys() const;
    Q_INVOKABLE QVariantList customKeyChoices() const;
    Q_INVOKABLE int validateCustomKey(int index, int modifiers, int vk) const;
    Q_INVOKABLE int saveCustomKey(int index, const QString& name, int modifiers, int vk);
    Q_INVOKABLE void removeCustomKey(int index);
    Q_INVOKABLE int vkFromQtKey(int qtKey) const;
    Q_INVOKABLE int maxCustomKeys() const;
    Q_INVOKABLE void sendStreamCustomKey(int index);
    Q_INVOKABLE void toggleStreamMenuHidden();
    // macOS: keep the menu above native (Spaces) and SDL fullscreen windows.
    Q_INVOKABLE void prepareStreamMenuWindow(QWindow* window);
    void toggleStreamGuestMenuHidden();

    static
    void getDecoderInfo(SDL_Window* window,
                        bool& isHardwareAccelerated, bool& isFullScreenOnly,
                        bool& isHdrSupported, QSize& maxResolution);

    static Session* get()
    {
        return s_ActiveSession;
    }

    Overlay::OverlayManager& getOverlayManager()
    {
        return m_OverlayManager;
    }

    void flushWindowEvents();

signals:
    void stageStarting(QString stage);

    void stageFailed(QString stage, int errorCode, QString failingPorts);

    void connectionStarted();
    void firstFramePresented();
    void streamWindowCreated();
    void streamMenuChanged();
    void streamMenuPresentation(QRect stream, QRect display, QString displayName, bool visible, bool open);

    void displayLaunchError(QString text);

    void displayLaunchWarning(QString text);

    void quitStarting();

    void sessionFinished(int portTestResult);

    // Emitted after sessionFinished() when the session is ready to be destroyed
    void readyForDeletion();

private:
    void finishStreamControls();
    void postStreamMenuCommand(StreamMenuState::Command command);
    void postStreamMenuAction(StreamMenuState::Action action, int argument = 0);
    void applyStreamMenuAction(StreamMenuState::Action action, int argument);
    void applyWindowMode(Uint32 fullScreenFlags);
    void applyStreamMenuCommand(StreamMenuState::Command command);
    void updateStreamMenu(bool force = false);
    void applyStreamMenuPresentation(const QRect& stream, const QRect& display, const QString& displayName,
                                    bool visible, bool open);

    void execInternal();
    void showStreamWindow();
    void revealStreamWindow();

    bool initialize();

    bool startConnectionAsync();

    bool validateLaunch(SDL_Window* testWindow);

    void emitLaunchWarning(QString text);

    bool populateDecoderProperties(SDL_Window* window);

    IAudioRenderer* createAudioRenderer(const POPUS_MULTISTREAM_CONFIGURATION opusConfig);

    bool initializeAudioRenderer();

    bool testAudio(int audioConfiguration);

    int getAudioRendererCapabilities(int audioConfiguration);

    void getWindowDimensions(int& x, int& y,
                             int& width, int& height);

    void toggleFullscreen();

    void notifyMouseEmulationMode(bool enabled);

    void updateOptimalWindowDisplayMode();

    enum class DecoderAvailability {
        None,
        Software,
        Hardware
    };

    static
    DecoderAvailability getDecoderAvailability(SDL_Window* window,
                                               StreamingPreferences::VideoDecoderSelection vds,
                                               int videoFormat, int width, int height, int frameRate);

    static
    bool chooseDecoder(StreamingPreferences::VideoDecoderSelection vds,
                       SDL_Window* window, int videoFormat, int width, int height,
                       int frameRate, bool enableVsync, bool enableFramePacing,
                       bool testOnly,
                       IVideoDecoder*& chosenDecoder);

    static
    void clStageStarting(int stage);

    static
    void clStageFailed(int stage, int errorCode);

    static
    void clConnectionTerminated(int errorCode);

    static
    void clLogMessage(const char* format, ...);

    static
    void clRumble(unsigned short controllerNumber, unsigned short lowFreqMotor, unsigned short highFreqMotor);

    static
    void clConnectionStatusUpdate(int connectionStatus);

    static
    void clSetHdrMode(bool enabled);

    static
    void clRumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger);

    static
    void clSetMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz);

    static
    void clSetControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b);

    static
    int arInit(int audioConfiguration,
               const POPUS_MULTISTREAM_CONFIGURATION opusConfig,
               void* arContext, int arFlags);

    static
    void arCleanup();

    static
    void arDecodeAndPlaySample(char* sampleData, int sampleLength);

    static
    int drSetup(int videoFormat, int width, int height, int frameRate, void*, int);

    static
    void drCleanup();

    static
    int drSubmitDecodeUnit(PDECODE_UNIT du);

    StreamingPreferences* m_Preferences;
    bool m_IsFullScreen;
    SupportedVideoFormatList m_SupportedVideoFormats; // Sorted in order of descending priority
    STREAM_CONFIGURATION m_StreamConfig;
    DECODER_RENDERER_CALLBACKS m_VideoCallbacks;
    AUDIO_RENDERER_CALLBACKS m_AudioCallbacks;
    NvComputer* m_Computer;
    std::shared_ptr<NvComputer> m_OwnedComputer;
    ConnectionCancellation m_ConnectionCancellation = std::make_shared<std::atomic_bool>(false);
    std::atomic_bool m_FirstFramePresented{false};
    std::atomic_bool m_RevealComplete{true};
    std::atomic_bool m_ActivateOnReveal{true};
    bool m_CaptureOnFocus = false;
    bool m_ManagedDesktop = false;
    bool m_FreshlyPaired = false;
    bool m_PreferVirtualDisplay = false;
    StreamGuestController* m_StreamGuests = nullptr;
    std::atomic_bool m_StreamControlsEnded{false};
    std::atomic_bool m_StreamMenuAllowed{false}, m_StreamInputReady{false};
    StreamMenuState m_StreamMenuState;
    Uint32 m_StreamMenuSerial = 0, m_MenuFocusLostAt = 0, m_MenuSampleAt = 0;
    bool m_MenuWindowFocused = false;
    QRect m_StreamMenuBounds;
    bool m_StreamMenuVisible = false, m_StreamMenuOpen = false;
    int m_StreamWindowMode = StreamMenuState::ModeWindowed;
    std::atomic_int m_StreamWindowModeLive{StreamMenuState::ModeWindowed};
    std::atomic_bool m_QuitAppRequested{false};
    bool m_MenuGeometryWarning = false;
    NvApp m_App;
    SDL_Window* m_Window;
    IVideoDecoder* m_VideoDecoder;
    SDL_SpinLock m_DecoderLock;
    bool m_AudioDisabled;
    bool m_AudioMuted;
    Uint32 m_FullScreenFlag;
    QWindow* m_QtWindow;
    bool m_ThreadedExec;
    bool m_UnexpectedTermination;
    SdlInputHandler* m_InputHandler;

    // Optional side-channel (NOT part of the GameStream/Moonlight protocol) that captures this
    // PC's own microphone and forwards it to the "Space Connect Mic Bridge" companion program
    // running on the host, when StreamingPreferences::enableMicForwarding is set.
    MicForwarder* m_MicForwarder;
    QMutex m_MicLock;
    QPointer<QObject> m_MicRequest;
    bool m_MicManaged = false;
    int m_MouseEmulationRefCount;
    int m_FlushingWindowEventsRef;

    bool m_AsyncConnectionSuccess;
    int m_PortTestResults;

    int m_ActiveVideoFormat;
    int m_ActiveVideoWidth;
    int m_ActiveVideoHeight;
    int m_ActiveVideoFrameRate;

    OpusMSDecoder* m_OpusDecoder;
    IAudioRenderer* m_AudioRenderer;
    OPUS_MULTISTREAM_CONFIGURATION m_ActiveAudioConfig;
    OPUS_MULTISTREAM_CONFIGURATION m_OriginalAudioConfig;
    int m_AudioSampleCount;
    Uint32 m_DropAudioEndTime;

    Overlay::OverlayManager m_OverlayManager;

    static CONNECTION_LISTENER_CALLBACKS k_ConnCallbacks;
    static Session* s_ActiveSession;
    static QSemaphore s_ActiveSessionSemaphore;
};
