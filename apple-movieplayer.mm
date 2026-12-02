//==============================================================================
// apple-movieplayer.mm — Apple AVFoundation movie backend (Metal port, 2 Dec 2026)
//
// Movie playback via AVAssetReader, shared by macOS and iOS. This file
// implements the MoviePlayer::XxxAVFoundationLocked() helpers declared in
// MoviePlayer.h; MoviePlayer.cpp dispatches to them when HAS_AVFOUNDATION
// is 1 (see the HAS_AVFOUNDATION block there). The design mirrors the
// Android MediaCodec backend (android-movieplayer.cpp) wherever the two
// overlap — same wall-clock master, same resume anchor, same one-frame
// pending model, same miniaudio ring — so the engine sees one behaviour
// on every platform. Only the decoder differs.
//
// How it works: OpenMovieAVFoundationLocked() builds an AVAssetReader over
// the file (filesystem path first, then the app bundle — see
// ResolveAppleMoviePath below) with a 32BGRA video output and a 16-bit
// 44.1 kHz stereo PCM audio output. AVAssetReader decodes on demand:
// UpdateFrameAVFoundationLocked() pulls samples only until the media time
// (resume anchor + wall-clock elapsed, like the Android backend), holds
// one video frame decoded ahead of its PTS as the pending frame, and
// drains audio into the shared Miniaudio::Stream ring.
//
// Pixel format — READ THIS before touching the present path: the reader
// delivers 32BGRA (the most widely supported AVAssetReader video format);
// the Metal overlay texture is RGBA8Unorm and MetalRenderer::RenderIntroMovie
// copies the shared frame as-is, so PresentVideoFrameAVFoundationLocked
// swizzles BGRA -> RGBA while copying into m_cpuFrameBuffer. The Apple
// backend is therefore the only backend that delivers true RGBA through
// GetCurrentFrameRGBA() (FFmpeg and MediaCodec deliver BGRA into the same
// buffer on their platforms). The swizzle costs one pass over the frame,
// once per presented frame — negligible next to the decode.
//
// Seeking: AVAssetReader cannot seek. SeekTo() and Stop() recreate the
// reader with a timeRange starting at the target (CreateAVFoundationReader
// below), which is the documented AVFoundation pattern; the reader is
// cheap to rebuild (no re-parse of the whole file — the asset stays open).
//
// Audio: the audio output settings request Linear PCM 16-bit 44.1 kHz
// stereo, so AVFoundation does the resample + downmix and the samples
// arriving here are already in the ring's format — no manual resampler
// (unlike the Android backend, whose decoder output needs resampling).
// When the engine disables movie audio (m_enableAudio) or the file has no
// audio track, no audio output is added and playback is video-only.
//
// Memory management: compiled WITHOUT ARC (Metal/CMakeLists.txt sets no
// -fobjc-arc), so every alloc/init/new/copy is balanced with an explicit
// release, CMSampleBufferRefs are CFRetained/CFReleased, and every entry
// point wraps its body in an @autoreleasepool (the engine thread has no
// pool of its own). AVAssetReader is NOT thread-safe across calls, so all
// reader access happens under MoviePlayer::m_mutex, exactly like the
// other backends (UpdateFrame takes the try-lock itself).
//
// Deployment floor macOS 12 / iOS 15 (Daniel's decision, 2 Dec 2026):
// AVAssetReader, AVAssetReaderTrackOutput and the AVFoundation keys used
// here predate the floor by years. Do NOT add MTL4-only or macOS 26-only
// APIs to this file.
//==============================================================================

// MoviePlayer.h FIRST: it includes Includes.h, which defines PLATFORM_IOS /
// PLATFORM_MACOS (via Platform.h, from __APPLE__ / TARGET_OS_*), and the
// guard below tests those macros — including it inside the guard (as this
// file did before) meant the guard could never be true, so the whole file
// compiled to an empty TU on Apple and the movie-player bridge symbols
// were missing at link. The include must stay above the guard.
#include "MoviePlayer.h"

#if defined(PLATFORM_IOS) || defined(PLATFORM_MACOS)

#import <TargetConditionals.h>
#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include "MiniaudioStream.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

// All Apple movie state for one open movie. Owned through the opaque
// void* MoviePlayer::m_avfoundation. Mirrors MovieMediaCodec (the Android
// struct in android-movieplayer.h) where the two backends overlap:
// resumePtsRel / eof / firstVideoPts / the held pending frame / the audio
// backlog drained into the miniaudio ring.
struct MovieAVFoundation
{
    AVAsset* asset = nil;                     // retained (kept to rebuild the reader on seek)
    AVAssetTrack* videoTrack = nil;           // retained (nil = no video track)
    AVAssetTrack* audioTrack = nil;           // retained (nil = no audio track)
    AVAssetReader* reader = nil;              // retained (nil until CreateAVFoundationReader)
    AVAssetReaderTrackOutput* videoOutput = nil;  // retained (nil = no video output)
    AVAssetReaderTrackOutput* audioOutput = nil;  // retained (nil = no audio output)
    // Miniaudio ring the decoded movie audio is written into (same role
    // as MovieMediaCodec::audioStream on Android).
    Miniaudio::Stream* audioStream = nullptr;

    // Video geometry. srcW/srcH are the visible size; outW/outH are the
    // size delivered into m_cpuFrameBuffer. AVAssetReader does not scale,
    // so out == src (native size); the Metal renderer scales into the
    // overlay when the sizes differ (nearest-neighbour, RenderIntroMovie).
    int srcW = 0;
    int srcH = 0;
    int outW = 0;
    int outH = 0;

    double firstVideoPts = -1.0;  // seconds, absolute (first frame's PTS)
    double durationSecs = 0.0;
    double resumePtsRel = 0.0;    // media-time anchor captured by Play()/SeekTo()

    bool inputEof = false;   // video reader exhausted (status Completed/Failed)
    bool videoEof = false;   // video output returned no more samples
    bool audioEof = false;   // audio output returned no more samples

    // One video frame decoded ahead of its PTS, held exactly like
    // MovieMediaCodec::pending: the sample is NOT released until the frame
    // is due, and no further video samples are read while it is held.
    CMSampleBufferRef pendingSample = nullptr;
    double pendingPtsRel = 0.0;

    // Decoded audio (44.1 kHz stereo s16, already in ring format)
    // waiting for room in the ring.
    std::vector<int16_t> audioBacklog;
};

namespace
{
    // Decode bounds, mirroring the Android backend (android-movieplayer.cpp):
    // kMediaCodecMaxStepsPerCall (64) and kMediaCodecAudioRingTarget (8192).
    constexpr int kAVFoundationMaxStepsPerCall = 64;
    constexpr size_t kAVFoundationAudioBacklogTarget = 8192;  // frames (~186 ms)

    // Resolve a movie path to a filesystem path AVFoundation can open.
    // (1) The path as given — covers absolute paths and cwd-relative
    //     Assets/... paths.  (2) The app bundle: the engine passes paths
    //     like "Assets/Intro/test1.mp4", so split the last component into
    //     name/type and look it up in the bundle under the directory part.
    // Returns "" when neither resolves.
    std::string ResolveAppleMoviePath(const std::string& narrow)
    {
        @autoreleasepool
        {
            NSFileManager* fm = [NSFileManager defaultManager];
            NSString* asGiven = [NSString stringWithUTF8String:narrow.c_str()];
            if (asGiven && [fm fileExistsAtPath:asGiven])
                return narrow;

            // Bundle lookup: "Assets/Intro/test1.mp4" -> name "test1",
            // type "mp4", directory "Assets/Intro".
            NSString* last = asGiven ? [asGiven lastPathComponent] : nil;
            NSString* dir = asGiven ? [asGiven stringByDeletingLastPathComponent] : nil;
            NSString* name = last ? [last stringByDeletingPathExtension] : nil;
            NSString* type = last ? [last pathExtension] : nil;
            if (name && [name length] > 0)
            {
                NSString* bundlePath = [[NSBundle mainBundle]
                    pathForResource:name ofType:type inDirectory:dir];
                if (bundlePath)
                    return std::string([bundlePath UTF8String]);
                // Also try without the directory (a flat Resources layout).
                bundlePath = [[NSBundle mainBundle] pathForResource:name ofType:type];
                if (bundlePath)
                    return std::string([bundlePath UTF8String]);
            }
            return std::string();
        }
    }

    // Release the held pending sample (if any). The sample is CFRetained
    // when stored, so exactly one CFRelease balances it.
    void ReleasePendingSample(MovieAVFoundation* mc)
    {
        if (mc->pendingSample)
        {
            CFRelease(mc->pendingSample);
            mc->pendingSample = nullptr;
        }
        mc->pendingPtsRel = 0.0;
    }

    // Reset the per-play-run decoder state after a seek or a Stop (mirrors
    // the flag resets in the Android SeekTo/Stop). Does NOT touch the
    // reader itself — the caller recreates it.
    void ResetAVFoundationRunState(MovieAVFoundation* mc)
    {
        ReleasePendingSample(mc);
        mc->inputEof = false;
        mc->videoEof = false;
        mc->audioEof = false;
        mc->firstVideoPts = -1.0;
        mc->pendingPtsRel = 0.0;
        mc->audioBacklog.clear();
    }
}

// Free every handle in the struct (reader cancelled then released, audio
// stream stopped then deleted). Safe on nullptr and on a partially
// initialised struct; does not free the struct itself.
void FreeMovieAVFoundation(MovieAVFoundation* mc)
{
    if (!mc)
        return;
    ReleasePendingSample(mc);
    if (mc->reader)
    {
        [mc->reader cancelReading];
        [mc->reader release];
        mc->reader = nullptr;
    }
    if (mc->videoOutput)
    {
        [mc->videoOutput release];
        mc->videoOutput = nullptr;
    }
    if (mc->audioOutput)
    {
        [mc->audioOutput release];
        mc->audioOutput = nullptr;
    }
    if (mc->audioStream)
    {
        mc->audioStream->Stop();
        delete mc->audioStream;
        mc->audioStream = nullptr;
    }
    if (mc->videoTrack)
    {
        [mc->videoTrack release];
        mc->videoTrack = nullptr;
    }
    if (mc->audioTrack)
    {
        [mc->audioTrack release];
        mc->audioTrack = nullptr;
    }
    if (mc->asset)
    {
        [mc->asset release];
        mc->asset = nullptr;
    }
}

// Close the currently open movie (if any) and clear all playback state.
// Caller must hold m_mutex. Mirrors CloseMediaCodecLocked.
void MoviePlayer::CloseAVFoundationLocked()
{
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(m_avfoundation);
    if (mc)
    {
        FreeMovieAVFoundation(mc);
        delete mc;
        m_avfoundation = nullptr;
    }
    m_isPlaying.store(false);
    m_isPaused.store(false);
    m_hasVideo.store(false);
    m_hasAudio.store(false);
    m_hasNewFrame.store(false);
    m_videoWidth = 0;
    m_videoHeight = 0;
    m_videoDuration = 0;
    m_llCurrentPosition.store(0);
    m_playStartMediaTime = -1;
    m_cpuFrameBuffer.clear();
    m_cpuFrameWidth = 0;
    m_cpuFrameHeight = 0;
}

namespace
{
    // (Re)build the AVAssetReader over mc->asset, starting at startSeconds
    // (absolute media time; 0 for a fresh open). AVAssetReader cannot seek,
    // so SeekTo/Stop recreate the reader through here with a timeRange.
    // Returns false when the reader cannot be built or started; on failure
    // the old reader (if any) is left in place and the caller fails the
    // operation. Caller must hold m_mutex.
    bool CreateAVFoundationReader(MovieAVFoundation* mc, double startSeconds)
    {
        @autoreleasepool
        {
            if (!mc->asset)
                return false;
            NSError* error = nil;
            AVAssetReader* reader = [AVAssetReader assetReaderWithAsset:mc->asset error:&error];
            if (!reader)
                return false;

            // Time range: from the start point to the end of the asset.
            // (A zero/negative duration means "to the end".)
            const double duration = mc->durationSecs > 0.0 ? mc->durationSecs : 0.0;
            const double start = startSeconds < 0.0 ? 0.0 : startSeconds;
            if (start > 0.0 && duration > start)
            {
                CMTime startTime = CMTimeMakeWithSeconds(start, 600);
                CMTime rangeDuration = CMTimeMakeWithSeconds(duration - start, 600);
                reader.timeRange = CMTimeRangeMake(startTime, rangeDuration);
            }

            AVAssetReaderTrackOutput* videoOutput = nil;
            if (mc->videoTrack)
            {
                // 32BGRA: the most widely supported AVAssetReader video
                // format. The BGRA -> RGBA swizzle happens in
                // PresentVideoFrameAVFoundationLocked.
                NSDictionary* settings = @{
                    (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)
                };
                videoOutput = [[AVAssetReaderTrackOutput alloc]
                    initWithTrack:mc->videoTrack outputSettings:settings];
                if (videoOutput && [reader canAddOutput:videoOutput])
                    [reader addOutput:videoOutput];
                else
                {
                    [videoOutput release];
                    videoOutput = nil;
                }
            }

            AVAssetReaderTrackOutput* audioOutput = nil;
            if (mc->audioTrack && mc->audioStream)
            {
                // Linear PCM 16-bit 44.1 kHz stereo: AVFoundation does the
                // resample + downmix, so the samples arrive already in the
                // miniaudio ring's format (no manual resampler needed).
                NSDictionary* settings = @{
                    AVFormatIDKey : @(kAudioFormatLinearPCM),
                    AVLinearPCMBitDepthKey : @16,
                    AVLinearPCMIsFloatKey : @NO,
                    AVLinearPCMIsNonInterleaved : @NO,
                    AVSampleRateKey : @(Miniaudio::kSampleRate),
                    AVNumberOfChannelsKey : @2
                };
                audioOutput = [[AVAssetReaderTrackOutput alloc]
                    initWithTrack:mc->audioTrack outputSettings:settings];
                if (audioOutput && [reader canAddOutput:audioOutput])
                    [reader addOutput:audioOutput];
                else
                {
                    [audioOutput release];
                    audioOutput = nil;
                }
            }

            if (![reader startReading])
            {
                [videoOutput release];
                [audioOutput release];
                [reader release];
                return false;
            }

            // The new reader replaces the old one (Stop/SeekTo path).
            if (mc->reader)
            {
                [mc->reader cancelReading];
                [mc->reader release];
            }
            if (mc->videoOutput)
                [mc->videoOutput release];
            if (mc->audioOutput)
                [mc->audioOutput release];
            mc->reader = reader;
            mc->videoOutput = videoOutput;
            mc->audioOutput = audioOutput;
            return true;
        }
    }
}

bool MoviePlayer::OpenMovieAVFoundationLocked(const std::wstring& filePath)
{
    // Close any movie already open.
    CloseAVFoundationLocked();

    const std::string narrow = NarrowPathForFstream(filePath);
    const std::string resolved = ResolveAppleMoviePath(narrow);
    if (resolved.empty())
    {
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Could not open movie file (not on disk or in the bundle).");
        return false;
    }

    MovieAVFoundation* mc = new MovieAVFoundation();
    @autoreleasepool
    {
        NSString* nsPath = [NSString stringWithUTF8String:resolved.c_str()];
        NSURL* url = [NSURL fileURLWithPath:nsPath];
        AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
        if (!asset)
        {
            delete mc;
            Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Could not create the asset for the movie file.");
            return false;
        }
        mc->asset = [asset retain];

        // ---- Find the video and audio tracks ----
        NSArray* videoTracks = [asset tracksWithMediaType:AVMediaTypeVideo];
        NSArray* audioTracks = [asset tracksWithMediaType:AVMediaTypeAudio];
        if ([videoTracks count] > 0)
            mc->videoTrack = [[videoTracks objectAtIndex:0] retain];
        if ([audioTracks count] > 0)
            mc->audioTrack = [[audioTracks objectAtIndex:0] retain];
        if (!mc->videoTrack && !mc->audioTrack)
        {
            FreeMovieAVFoundation(mc);
            delete mc;
            Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Movie has no video or audio stream.");
            return false;
        }

        const double duration = CMTimeGetSeconds(asset.duration);
        mc->durationSecs = (duration > 0.0 && std::isfinite(duration)) ? duration : 0.0;
        if (mc->videoTrack)
        {
            CGSize size = [mc->videoTrack naturalSize];
            mc->srcW = static_cast<int>(size.width);
            mc->srcH = static_cast<int>(size.height);
        }

        // ---- Audio stream (only when the engine wants movie audio) ----
        if (mc->audioTrack && m_enableAudio)
        {
            mc->audioStream = new Miniaudio::Stream();
            if (!mc->audioStream->IsReady())
            {
                delete mc->audioStream;
                mc->audioStream = nullptr;
                // Video-only fallback: release the retained track (the
                // release must come before the nil assignment).
                [mc->audioTrack release];
                mc->audioTrack = nil;
            }
        }
        else
        {
            // No audio wanted (or no audio track): drop the track so no
            // audio output is added. (Releasing the retained track here
            // keeps the struct's invariant: audioTrack != nil means the
            // audio path is live.)
            if (mc->audioTrack)
            {
                [mc->audioTrack release];
                mc->audioTrack = nil;
            }
        }

        // AVAssetReader does not scale, so the delivered size is the
        // native video size; the Metal renderer scales into the overlay.
        mc->outW = mc->srcW;
        mc->outH = mc->srcH;

        m_videoDuration = static_cast<LONGLONG>(mc->durationSecs * 10000000.0);
        m_videoWidth = static_cast<uint32_t>(mc->srcW > 0 ? mc->srcW : 0);
        m_videoHeight = static_cast<uint32_t>(mc->srcH > 0 ? mc->srcH : 0);

        // Build the reader (start 0). This also creates the outputs, so
        // m_hasVideo / m_hasAudio reflect what the reader accepted, not
        // just what the asset advertises.
        if (!CreateAVFoundationReader(mc, 0.0))
        {
            FreeMovieAVFoundation(mc);
            delete mc;
            Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Could not start reading the movie file.");
            return false;
        }
        m_hasVideo.store(mc->videoOutput != nullptr);
        m_hasAudio.store(mc->audioOutput != nullptr && mc->audioStream != nullptr);
        if (!m_hasVideo.load() && !m_hasAudio.load())
        {
            FreeMovieAVFoundation(mc);
            delete mc;
            Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] No usable video or audio output for this movie.");
            return false;
        }
        m_avfoundation = mc;

        // Decode the opening frame so the first GetCurrentFrameRGBA() is
        // not empty even before Play() is called. This also anchors
        // m_playStartMediaTime to the first frame's PTS.
        if (mc->videoOutput)
        {
            DecodeUntilAVFoundationLocked(-1.0);
            if (mc->firstVideoPts >= 0.0)
                m_playStartMediaTime = static_cast<LONGLONG>(mc->firstVideoPts * 10000000.0);
        }
        return true;
    }
}

bool MoviePlayer::PlayAVFoundationLocked()
{
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(m_avfoundation);
    if (!mc)
    {
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Play called with no movie open.");
        return false;
    }
    // Capture the resume anchor ONCE: the relative PTS of the frame being
    // shown when Play() is called (0 for a fresh play, the paused PTS on
    // resume). UpdateFrameAVFoundationLocked() adds the wall-clock elapsed
    // to this — it must NOT recompute the anchor from m_llCurrentPosition
    // on every call, because that member advances as frames are presented
    // and would double-count the elapsed time (video running at ~2x).
    mc->resumePtsRel = (m_playStartMediaTime >= 0)
        ? static_cast<double>(m_llCurrentPosition.load() - m_playStartMediaTime) / 10000000.0
        : 0.0;
    m_playStartWallTime = std::chrono::steady_clock::now();
    m_isPaused.store(false);
    m_isPlaying.store(true);
    if (mc->audioStream)
        mc->audioStream->Start();
    return true;
}

bool MoviePlayer::PauseAVFoundationLocked()
{
    if (!m_isPlaying.load() || m_isPaused.load())
        return false;
    // m_llCurrentPosition already holds the PTS of the last presented
    // frame, so Play() resumes the clock from exactly here.
    m_isPaused.store(true);
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(m_avfoundation);
    if (mc && mc->audioStream)
        mc->audioStream->Stop();
    return true;
}

bool MoviePlayer::StopAVFoundationLocked()
{
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(m_avfoundation);
    if (!mc)
        return false;
    if (mc->audioStream)
        mc->audioStream->Stop();
    m_isPlaying.store(false);
    m_isPaused.store(false);
    // Seek back to the start so a later Play() replays from the beginning:
    // AVAssetReader cannot seek, so rebuild the reader from 0.
    ResetAVFoundationRunState(mc);
    if (!CreateAVFoundationReader(mc, 0.0))
        return false;
    m_llCurrentPosition.store(m_playStartMediaTime >= 0 ? m_playStartMediaTime : 0);
    mc->resumePtsRel = 0.0;
    return true;
}

bool MoviePlayer::ResetAVFoundationLocked()
{
    CloseAVFoundationLocked();
    return true;
}

bool MoviePlayer::SeekToAVFoundationLocked(double timeInSeconds)
{
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(m_avfoundation);
    if (!mc || !mc->asset)
        return false;
    // Absolute media time of the seek target (the first frame's PTS plus
    // the requested offset), computed BEFORE firstVideoPts is reset.
    const double seekAbs = (mc->firstVideoPts >= 0.0 ? mc->firstVideoPts : 0.0) + timeInSeconds;
    ResetAVFoundationRunState(mc);
    // AVAssetReader cannot seek: rebuild the reader with a timeRange
    // starting at the target.
    if (!CreateAVFoundationReader(mc, seekAbs))
        return false;
    // Re-anchor the clock at the seek target (relative to the first frame).
    m_llCurrentPosition.store(m_playStartMediaTime +
        static_cast<LONGLONG>(timeInSeconds * 10000000.0));
    mc->resumePtsRel = timeInSeconds;
    m_playStartWallTime = std::chrono::steady_clock::now();
    return true;
}

bool MoviePlayer::UpdateFrameAVFoundationLocked()
{
    if (!m_isPlaying.load() || m_isPaused.load())
        return false;
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(m_avfoundation);
    if (!mc)
        return false;

    std::unique_lock<std::recursive_mutex> updateLock(m_mutex, std::try_to_lock);
    if (!updateLock.owns_lock())
        return false;

    // Media time, in seconds relative to the first video frame: the
    // resume anchor captured in Play()/SeekTo() plus the wall-clock
    // elapsed since then. (The anchor is fixed for the whole play run;
    // recomputing it from m_llCurrentPosition would double-count.)
    const double elapsed = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - m_playStartWallTime).count();
    const double mediaTimeRel = mc->resumePtsRel + elapsed;

    const bool presented = DecodeUntilAVFoundationLocked(mediaTimeRel);

    // End of movie: the reader drained (unlike the FFmpeg path, which
    // stops at file exhaustion, the AVFoundation path drains the reader
    // fully, so the tail is not cut). Video ends on the duration; an
    // audio-only movie ends when the ring has drained.
    if (mc->inputEof && mc->videoEof)
    {
        if (m_hasVideo.load())
        {
            if (mc->durationSecs > 0.0 && mediaTimeRel >= mc->durationSecs)
            {
                m_isPlaying.store(false);
                if (mc->audioStream)
                    mc->audioStream->Stop();
            }
        }
        else if (mc->audioStream && mc->audioStream->Readable() == 0 && mc->audioBacklog.empty())
        {
            m_isPlaying.store(false);
        }
    }
    return presented;
}

// Decode video + audio until the media time, mirroring
// DecodeUntilMediaCodecLocked: at most kAVFoundationMaxStepsPerCall
// reader pulls per call, one video frame held as pending ahead of its
// PTS, audio drained into the backlog (bounded — the reader is not
// allowed to run ahead of playback by more than the backlog target).
// Returns true when a video frame was presented this call. Caller must
// hold m_mutex (UpdateFrame takes the try-lock itself).
bool MoviePlayer::DecodeUntilAVFoundationLocked(double mediaTimeRel)
{
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(m_avfoundation);
    if (!mc || !mc->reader)
        return false;
    bool presented = false;

    // Present the held pending frame when it is due.
    if (mc->pendingSample && mediaTimeRel >= 0 && mc->pendingPtsRel <= mediaTimeRel)
    {
        CMSampleBufferRef sample = mc->pendingSample;
        mc->pendingSample = nullptr;
        const double ptsRel = mc->pendingPtsRel;
        mc->pendingPtsRel = 0.0;
        // The sample's absolute PTS is firstVideoPts + ptsRel.
        const double ptsAbs = (mc->firstVideoPts >= 0.0 ? mc->firstVideoPts : 0.0) + ptsRel;
        PresentVideoFrameAVFoundationLocked(mc, sample, ptsAbs);
        CFRelease(sample);
        presented = true;
    }

    int steps = 0;
    while (steps < kAVFoundationMaxStepsPerCall)
    {
        // Stop reading video while a frame is held as pending (the
        // pending model bounds how far ahead samples are pulled).
        if (!mc->pendingSample && mc->videoOutput && !mc->videoEof)
        {
            CMSampleBufferRef sample = [mc->videoOutput copyNextSampleBuffer];
            if (!sample)
            {
                // No more video samples: the reader is done (Completed)
                // or failed — either way the video stream is over.
                mc->videoEof = true;
                if (mc->reader.status == AVAssetReaderStatusCompleted ||
                    mc->reader.status == AVAssetReaderStatusFailed)
                    mc->inputEof = true;
            }
            else
            {
                const double ptsAbs = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample));
                if (mc->firstVideoPts < 0.0)
                    mc->firstVideoPts = ptsAbs;
                const double ptsRel = ptsAbs - mc->firstVideoPts;
                if (mediaTimeRel < 0 || ptsRel <= mediaTimeRel)
                {
                    PresentVideoFrameAVFoundationLocked(mc, sample, ptsAbs);
                    CFRelease(sample);
                    presented = true;
                }
                else
                {
                    // Decoded ahead of its PTS: hold it (retained) and
                    // stop reading video until it is due.
                    mc->pendingSample = static_cast<CMSampleBufferRef>(CFRetain(sample));
                    mc->pendingPtsRel = ptsRel;
                    CFRelease(sample);
                }
            }
            ++steps;
        }

        // Audio: drain whatever the reader has, up to the backlog bound.
        // (The reader already outputs 44.1 kHz stereo s16, so no
        // resampling — the samples go straight into the backlog.)
        if (mc->audioOutput && !mc->audioEof && mc->audioStream &&
            mc->audioBacklog.size() < kAVFoundationAudioBacklogTarget * 2)
        {
            CMSampleBufferRef sample = [mc->audioOutput copyNextSampleBuffer];
            if (!sample)
            {
                mc->audioEof = true;
            }
            else
            {
                CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
                if (block)
                {
                    // Copy the PCM out (CopyDataBytes handles a
                    // non-contiguous block buffer; GetDataPointer would
                    // fail on one). The samples are already 44.1 kHz
                    // stereo s16 — the reader's output settings did the
                    // resample + downmix.
                    const size_t length = CMBlockBufferGetDataLength(block);
                    if (length > 0)
                    {
                        std::vector<uint8_t> pcm(length);
                        if (CMBlockBufferCopyDataBytes(block, 0, length, pcm.data()) == kCMBlockBufferNoErr)
                            QueueAudioAVFoundationLocked(mc, pcm.data(), length);
                    }
                }
                CFRelease(sample);
            }
            ++steps;
        }

        // Nothing left to read on either stream this call.
        if ((mc->pendingSample || !mc->videoOutput || mc->videoEof) &&
            (!mc->audioOutput || mc->audioEof || !mc->audioStream ||
             mc->audioBacklog.size() >= kAVFoundationAudioBacklogTarget * 2))
            break;
    }

    DrainAudioBacklogAVFoundationLocked(mc);
    return presented;
}

// Convert one decoded video frame into the CPU RGBA buffer at the native
// video size and publish it. ptsAbsSeconds is the frame PTS in seconds
// (absolute); it is stored in m_llCurrentPosition in MF 100-ns units,
// like the Windows path. sample is one reader video sample (32BGRA pixel
// buffer, passed as void* so MoviePlayer.h stays free of AVFoundation
// types — same shape as the FFmpeg helper's void* frame); the BGRA ->
// RGBA swizzle happens here because the Metal overlay texture is
// RGBA8Unorm (see the file header). Caller must hold m_mutex.
void MoviePlayer::PresentVideoFrameAVFoundationLocked(void* mcVoid, void* sampleVoid, double ptsAbsSeconds)
{
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(mcVoid);
    CMSampleBufferRef sample = static_cast<CMSampleBufferRef>(sampleVoid);
    if (!mc || !sample || mc->outW <= 0 || mc->outH <= 0 || mc->srcW <= 0 || mc->srcH <= 0)
        return;
    CVImageBufferRef image = CMSampleBufferGetImageBuffer(sample);
    if (!image)
        return;
    CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
    const uint8_t* base = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(image));
    const size_t bytesPerRow = CVPixelBufferGetBytesPerRow(image);
    const size_t width = static_cast<size_t>(CVPixelBufferGetWidth(image));
    const size_t height = static_cast<size_t>(CVPixelBufferGetHeight(image));
    if (base && bytesPerRow >= width * 4 && width > 0 && height > 0)
    {
        const size_t bytes = static_cast<size_t>(mc->outW) * static_cast<size_t>(mc->outH) * 4;
        if (m_cpuFrameBuffer.size() != bytes)
            m_cpuFrameBuffer.resize(bytes);
        // BGRA -> RGBA, row by row (the reader's row stride can exceed
        // width*4, and the delivered size can differ from outW/outH when
        // the track's natural size changes mid-stream — clamp to the
        // smaller of the two so the copy never overruns either buffer).
        const size_t copyW = width < static_cast<size_t>(mc->outW) ? width : static_cast<size_t>(mc->outW);
        const size_t copyH = height < static_cast<size_t>(mc->outH) ? height : static_cast<size_t>(mc->outH);
        for (size_t y = 0; y < copyH; ++y)
        {
            const uint8_t* srcRow = base + y * bytesPerRow;
            uint8_t* dstRow = m_cpuFrameBuffer.data() + y * static_cast<size_t>(mc->outW) * 4;
            for (size_t x = 0; x < copyW; ++x)
            {
                const uint8_t* s = srcRow + x * 4;
                uint8_t* d = dstRow + x * 4;
                d[0] = s[2];  // R
                d[1] = s[1];  // G
                d[2] = s[0];  // B
                d[3] = s[3];  // A
            }
        }
        m_cpuFrameWidth = static_cast<uint32_t>(mc->outW);
        m_cpuFrameHeight = static_cast<uint32_t>(mc->outH);
        m_llCurrentPosition.store(static_cast<LONGLONG>(ptsAbsSeconds * 10000000.0));
        m_hasNewFrame.store(true);
        m_lastFrameTime = std::chrono::steady_clock::now();
    }
    CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
}

// Drain queued audio from the backlog into the miniaudio ring.
// Caller must hold m_mutex.
void MoviePlayer::DrainAudioBacklogAVFoundationLocked(void* mcVoid)
{
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(mcVoid);
    if (!mc || !mc->audioStream || mc->audioBacklog.empty())
        return;
    const size_t frames = mc->audioBacklog.size() / 2;
    const size_t written = mc->audioStream->Write(mc->audioBacklog.data(), frames);
    if (written >= frames)
    {
        mc->audioBacklog.clear();
    }
    else if (written > 0)
    {
        mc->audioBacklog.erase(mc->audioBacklog.begin(),
            mc->audioBacklog.begin() + static_cast<std::ptrdiff_t>(written * 2));
    }
}

// Queue one decoded audio buffer into the backlog (drained into the ring
// by DrainAudioBacklogAVFoundationLocked, so nothing is lost when the
// ring is momentarily full). pcm is already 44.1 kHz stereo s16 — the
// reader's output settings did the resample + downmix — so this only
// appends. Caller must hold m_mutex.
void MoviePlayer::QueueAudioAVFoundationLocked(void* mcVoid, const uint8_t* pcm, size_t byteCount)
{
    MovieAVFoundation* mc = static_cast<MovieAVFoundation*>(mcVoid);
    if (!mc || !pcm || byteCount == 0 || !mc->audioStream)
        return;
    const size_t sampleCount = byteCount / sizeof(int16_t);
    const size_t oldSize = mc->audioBacklog.size();
    mc->audioBacklog.resize(oldSize + sampleCount);
    std::memcpy(mc->audioBacklog.data() + oldSize, pcm, sampleCount * sizeof(int16_t));
}

#endif // PLATFORM_IOS || PLATFORM_MACOS
