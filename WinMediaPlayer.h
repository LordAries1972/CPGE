#pragma once

// Our General C++ System includes.
#include "Includes.h"

// These includes can be removed, if using this class for a different purpose.
#include "ThreadManager.h"
#include "SceneManager.h"

const int MCI_CMD_BUFFERSIZE = 2048;

// Link required Window dependencies
// We will clean this up later when
// we are using different platforms.
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfplay.lib")

using namespace Microsoft::WRL;

class MediaPlayer : public IMFPMediaPlayerCallback {
public:
    MediaPlayer();
    virtual ~MediaPlayer();

    // IUnknown methods
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObject) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    void Initialize(HWND hWnd);
    bool loadFile(const std::wstring& filePath);
    void play();
    void pause();
    void resume();
    void stop();
    void terminate();
    void applyPlayMusic(bool on);
    // setLoopTrack(true): a track that ends is started again instead of moving on.  setReservedTrack(): a file name the playlist never advances INTO on its own
    // (it is only played by requestTrack).  Set the reserved name before startPlaylistThread(): the player thread reads it without a lock.
    void setLoopTrack(bool on) { loopTrack.store(on); }
    void setReservedTrack(const std::wstring& name) { reservedTrack = name; }
    void setVolume(float volume);
    void fadeIn(int durationMs = 3000);
    void fadeOut(int durationMs = 3000);
    void seek(double positionMs);
    double getSeekPosition();

    // The track position (ms) as last sampled by the playlist thread itself (twice a second). Safe from any thread and never logs: the player is only ever touched on its own thread,
    // and a failed sample (a track change in progress) just keeps the previous value.  Use this - not getSeekPosition() - from game code.
    double currentPositionMs() const { return samplePosMs.load(); }
    // The track position extrapolated to NOW (ms): the last sample plus the time since it was taken (capped at 250 ms; no extrapolation while paused
    // or stopped).  With setFastPositionSampling(true) the player thread samples about every 15 ms instead of twice a second, so a rhythm game (Music
    // Master 2027) can lock its note clock to the song.  Safe from any thread.
    double currentPositionNowMs() const;
    void setFastPositionSampling(bool on) { fastSample.store(on); }
    // Like seek() but silent on failure (LOG_ERROR is fatal in this engine, and a seek right after a track change can legitimately fail).  Player thread / callback only.
    bool seekQuiet(double positionMs);

    // Asks the playlist thread to play `file` (matched by file name against the current track and the playlist) starting at `positionMs`, then continue the playlist from there.  The
    // work happens on the player's own thread (MFPlay's thread affinity); this only records the request.  False when the playlist thread is not running or the file is not in the list.
    // fadeOutMs > 0 (used by the global radio panel): the CURRENT song is first faded to silence over that time, then the new one is loaded, started silent and faded in over fadeInMs.
    // The fade-out runs on the player's own thread while it keeps pumping messages, so nothing blocks the game.  0 = the original instant switch.
    bool requestTrack(const std::wstring& file, double positionMs, int fadeOutMs = 0, int fadeInMs = 0);

    // config.myConfig.musicVolume as 0.0-1.0 (master volume is applied by the output device).
    static float ConfigMusicVolume();

    // Plays the playlist on the player's OWN thread.  Media Foundation's MFPlay processes Play() and delivers its events through the message queue of the thread that
    // CREATED the player, so that thread has to be a single-threaded apartment and keep pumping messages for as long as the music plays.  A player created on a game thread
    // that does neither loads and reports "Playback started" but stays silent.  Add the files with AddToPlaylist() first; the player then starts the first one, fades it
    // in, and moves through the list by itself.  Returns false if the playlist is empty or a thread is already running.  stopPlaylistThread() stops the music and joins.
    bool startPlaylistThread(HWND hWnd);
    void stopPlaylistThread();

    // The file now loaded, as a copy.  Thread-safe: with a playlist the player moves to the next track on its own thread, so read the
    // name through this instead of the public filePath member.
    std::wstring currentFile();

    // Asset scanning: every regular file under `root` whose extension equals `ext` (case-insensitive, e.g. L".mp3"), sorted by path so the
    // result is deterministic.  Unreadable folders are skipped silently.  recursive = false looks in `root` only.
    static std::vector<std::wstring> FindFiles(const std::wstring& root, const std::wstring& ext = L".mp3", bool recursive = true);

    // Replaces the playlist with every `ext` file found under `root` (see FindFiles), optionally shuffled (Fisher-Yates, a different order each
    // run).  Paths are stored absolute and normalised.  Returns how many files were added (0 = none found, playlist left empty).  Follow it with
    // startPlaylistThread() to play: e.g.  player.AddFolderToPlaylist(L"Assets").  Not for use while a playlist thread is running.
    size_t AddFolderToPlaylist(const std::wstring& root, const std::wstring& ext = L".mp3", bool shuffle = true, bool recursive = true);

    // Playlist management
    void AddToPlaylist(const std::wstring& filePath);
    void ClearPlaylist();
    void PlayNext();

    // Public Thread Safety Access
    std::mutex mtx;
    std::wstring filePath;

    // IMFPMediaPlayerCallback methods
    STDMETHODIMP_(void) OnMediaPlayerEvent(MFP_EVENT_HEADER* pEventHeader) override;

private:
    bool isValidAudioFile(const std::wstring& filePath);
    void playbackLoop();
    void cleanup();

    // Stops, SHUTS DOWN and releases the current MFPlay player.  IMFPMediaPlayer::Shutdown() is mandatory before the last Release: without it the
    // player's media session and audio renderer (WASAPI client) are left alive on Media Foundation's work-queue threads, orphaned, and later fault
    // inside MMDevApi.dll / AUDIOSES.DLL (access violation on a track change).  The pointer is detached under playerMtx first, so other threads
    // that took a playerSnapshot() keep a valid object (calls on it just return MF_E_SHUTDOWN).
    void releasePlayer();
    // A counted reference to the current player, taken under playerMtx.  Used by calls that can come from other threads (setVolume from the main
    // thread and the fade threads) so a concurrent track switch on the playlist thread can never free the object under them.
    ComPtr<IMFPMediaPlayer> playerSnapshot();

    std::mutex playerMtx;                       // guards swaps of mediaPlayer (held only for the pointer copy/swap, never across MF calls)
    std::atomic<DWORD> playerThreadId{ 0 };     // the playlist thread's id while it runs (0 = none): other threads only post requests to it
    std::atomic<int> playMusicRequest{ -1 };    // applyPlayMusic() from another thread: -1 none, 0 off, 1 on; the playlist thread applies it
    bool mfStarted = false;                     // MFStartup() succeeded in Initialize(): balance it with MFShutdown() when the thread ends

    bool bHasCleanedUp = false;
    std::vector<std::wstring> playlist;  // Playlist of files
    std::atomic<bool> loopTrack{ false };       // setLoopTrack()
    std::wstring reservedTrack;                 // setReservedTrack()
    size_t currentPlaylistIndex = 0;     // Current index in the playlist
    std::thread playbackThread;
    std::atomic<bool> bNotStarted{ false };
    std::atomic<bool> itemReady{ false };       // Set by MFP_EVENT_TYPE_MEDIAITEM_SET: Play() is only valid after this
    std::atomic<bool> pendingPlay{ false };     // play() was requested before the media item was ready
    std::atomic<bool> playing{ false };
    std::atomic<bool> paused{ false };
    std::atomic<bool> terminateFlag{ false };
    std::atomic<bool> threadQuit{ false };      // asks the playlist thread to finish
    std::atomic<double> samplePosMs{ 0.0 };     // currentPositionMs()
    std::atomic<long long> sampleAtUs{ 0 };     // steady-clock microseconds when samplePosMs was taken (currentPositionNowMs)
    std::atomic<bool> fastSample{ false };      // setFastPositionSampling(): sample every ~15 ms instead of every 500 ms
    std::wstring requestedTrack;                // requestTrack(): the playlist entry to play next (guarded by mtx)
    std::atomic<bool> trackRequested{ false };  // requestTrack(): the playlist thread should switch to requestedTrack
    std::atomic<double> requestedSeekMs{ -1.0 };// requestTrack(): where to start inside it (< 0: from the beginning)
    std::atomic<int> requestedFadeOutMs{ 0 };   // requestTrack(): fade the old song out over this long before switching (0 = switch at once)
    std::atomic<int> requestedFadeInMs{ 0 };    // requestTrack(): fade the new song in over this long (0 = the default 2 s)
    std::atomic<double> seekAfterLoad{ -1.0 };  // applied once the new media item is ready (see OnMediaPlayerEvent)
    std::atomic<bool> advanceRequested{ false };// a track ended: the playlist thread starts the next one (never from inside the MFPlay callback)
    std::atomic<float> volume{ 1.0f };
    HWND hwnd;

    ComPtr<IMFPMediaPlayer> mediaPlayer;
    std::atomic<ULONG> refCount{ 1 };    // Reference count for COM
};
