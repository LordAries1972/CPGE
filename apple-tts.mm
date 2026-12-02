//==============================================================================
// apple-tts.mm — Apple AVSpeechSynthesizer TTS backend (Metal port, 2 Dec 2026)
//
// Plain-C wrapper around AVSpeechSynthesizer, shared by macOS and iOS.
// The engine (TTSManager.cpp, Apple arm) talks to this file only through the
// AppleTTS_* C functions below — no Objective-C leaks into the engine, and
// the opaque void* handle keeps AVFoundation out of TTSManager.h.
//
// Deployment floor macOS 12 / iOS 15 (Daniel's decision, 2 Dec 2026):
// AVSpeechSynthesizer, AVSpeechUtterance and AVSpeechSynthesisVoice have
// existed since macOS 10.15 / iOS 7, so nothing here needs a newer SDK or an
// MTL4-era API.  Do NOT add MTL4-only or macOS 26-only APIs to this file.
//
// Memory management: this file is compiled WITHOUT ARC (Metal/CMakeLists.txt
// sets no -fobjc-arc), so every alloc/init/new/copy is balanced with an
// explicit release, and every C entry point wraps its body in an
// @autoreleasepool (the engine thread has no pool of its own, and the
// autoreleased NSString / NSArray temporaries would otherwise leak).
//
// Threading: AVSpeechSynthesizer delivers its delegate callbacks on a
// private queue, NOT the calling thread.  The delegate therefore never
// touches engine state directly — it forwards to the C callback registered
// at creation, and TTSManager.cpp owns the synchronisation (same shape as
// the Android JNI callback).  Speak/Stop/Pause/Continue are safe to call
// from any thread; AVSpeechSynthesizer serialises them internally.
//
// Utterance IDs: AVSpeechUtterance has no userInfo, so the delegate keeps
// a map from the utterance pointer (NSValue, non-retained) to the ID the
// engine assigned at Speak time.  Each finish/cancel callback reports
// exactly the utterance that ended, so a late callback for a flushed
// utterance cannot clear the state of the utterance that replaced it
// (same guard as the Android backend's utteranceSeq).  The map is guarded
// by @synchronized because Speak runs on the engine thread and the
// callbacks run on the synthesizer's queue.
//
// iOS audio session: on iOS the synthesizer plays through the shared audio
// session.  We request Playback + MixWithOthers once at creation so speech
// is audible while the game's own audio (miniaudio) keeps playing, and so
// speech does not silence other apps.  Best-effort only — a failure here
// must not fail TTS creation (the synthesizer still speaks through the
// default session).  macOS has no AVAudioSession; that block is compiled
// out there.
//==============================================================================

// Includes.h FIRST: it defines PLATFORM_IOS / PLATFORM_MACOS (via
// Platform.h, from __APPLE__ / TARGET_OS_*), and the guard below tests
// those macros — including it inside the guard (as this file did before)
// meant the guard could never be true, so the whole file compiled to an
// empty TU on Apple and the AppleTTS_* symbols were missing at link.
// The include must stay above the guard.
#include "Includes.h"

#if defined(PLATFORM_IOS) || defined(PLATFORM_MACOS)

#import <TargetConditionals.h>
#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>

#include <cstdlib>
#include <cstring>
#include <string>

//------------------------------------------------------------------------------
// C API (declared here; TTSManager.cpp repeats these prototypes in its Apple
// arm so no extra header is needed — keep the two sides in sync).
//------------------------------------------------------------------------------
typedef void (*AppleTTSUtteranceDoneCallback)(void* context, const char* utteranceId);

extern "C" {

void* AppleTTS_Create(void* context, AppleTTSUtteranceDoneCallback doneCallback);
void  AppleTTS_Destroy(void* handle);
bool  AppleTTS_Speak(void* handle, const char* utf8Text, const char* utteranceId,
                     float rate, float pitch, float volume, const char* languageTag);
bool  AppleTTS_Stop(void* handle);
bool  AppleTTS_Pause(void* handle);
bool  AppleTTS_Continue(void* handle);
bool  AppleTTS_IsSpeaking(void* handle);
bool  AppleTTS_SetLanguage(void* handle, const char* languageTag);
// Returns a malloc'd array of malloc'd UTF-8 BCP-47 tags; the caller frees
// it with AppleTTS_FreeVoiceTags.  *outCount is 0 on failure.  Duplicate
// languages (several voices per language) are returned once.
char** AppleTTS_GetVoiceTags(void* handle, int* outCount);
void   AppleTTS_FreeVoiceTags(char** tags, int count);

} // extern "C"

//------------------------------------------------------------------------------
// Delegate — forwards synthesizer callbacks to the registered C callback.
// Owned by the AppleTTS struct (retained); it holds only the context
// pointer, the function pointer and the utterance-ID map — never engine state.
//------------------------------------------------------------------------------
@interface AppleTTSDelegate : NSObject <AVSpeechSynthesizerDelegate>
{
    void* _context;                                   // TTSManager* (never owned)
    AppleTTSUtteranceDoneCallback _doneCallback;      // plain function pointer
    NSMutableDictionary* _utteranceIds;               // NSValue(utterance) -> NSString* ID
}
- (id)initWithContext:(void*)context doneCallback:(AppleTTSUtteranceDoneCallback)doneCallback;
- (void)registerUtterance:(AVSpeechUtterance*)utterance withId:(NSString*)utteranceId;
- (void)utteranceEnded:(AVSpeechUtterance*)utterance;
@end

@implementation AppleTTSDelegate

- (id)initWithContext:(void*)context doneCallback:(AppleTTSUtteranceDoneCallback)doneCallback
{
    self = [super init];
    if (self)
    {
        _context = context;
        _doneCallback = doneCallback;
        _utteranceIds = [[NSMutableDictionary alloc] init];
    }
    return self;
}

- (void)dealloc
{
    [_utteranceIds release];
    [super dealloc];
}

- (void)registerUtterance:(AVSpeechUtterance*)utterance withId:(NSString*)utteranceId
{
    if (!utterance || !utteranceId)
        return;
    @synchronized (self)
    {
        NSValue* key = [NSValue valueWithNonretainedObject:utterance];
        [_utteranceIds setObject:utteranceId forKey:key];
    }
}

- (void)utteranceEnded:(AVSpeechUtterance*)utterance
{
    NSString* utteranceId = nil;
    @synchronized (self)
    {
        NSValue* key = [NSValue valueWithNonretainedObject:utterance];
        utteranceId = [[_utteranceIds objectForKey:key] retain];
        [_utteranceIds removeObjectForKey:key];
    }
    // The callback fires even when the engine never registered this
    // utterance (defensive): a nil ID means "the current utterance" and
    // TTSManager treats it that way (see OnAppleUtteranceDone).
    if (_doneCallback)
        _doneCallback(_context, utteranceId ? [utteranceId UTF8String] : nullptr);
    [utteranceId release];
}

- (void)speechSynthesizer:(AVSpeechSynthesizer*)synthesizer
    didFinishSpeechUtterance:(AVSpeechUtterance*)utterance
{
    (void)synthesizer;
    [self utteranceEnded:utterance];
}

- (void)speechSynthesizer:(AVSpeechSynthesizer*)synthesizer
    didCancelSpeechUtterance:(AVSpeechUtterance*)utterance
{
    (void)synthesizer;
    [self utteranceEnded:utterance];
}

@end

//------------------------------------------------------------------------------
// Opaque handle.
//------------------------------------------------------------------------------
struct AppleTTS
{
    AVSpeechSynthesizer* synth = nil;                 // retained
    AppleTTSDelegate* delegate = nil;                 // retained
    std::string languageTag = "en-US";                // BCP-47 tag (default)
};

// Clamp helpers for the AVSpeechUtterance scales:
//   rate 0.0..1.0 (default 0.5), pitchMultiplier 0.5..2.0 (default 1.0),
//   volume 0.0..1.0 (default 1.0).
static float AppleTTSClampRate(float rate)   { return rate < 0.0f ? 0.0f : (rate > 1.0f ? 1.0f : rate); }
static float AppleTTSClampPitch(float pitch) { return pitch < 0.5f ? 0.5f : (pitch > 2.0f ? 2.0f : pitch); }
static float AppleTTSClampVolume(float vol)  { return vol < 0.0f ? 0.0f : (vol > 1.0f ? 1.0f : vol); }

extern "C" {

void* AppleTTS_Create(void* context, AppleTTSUtteranceDoneCallback doneCallback)
{
    @autoreleasepool
    {
        AppleTTS* tts = new AppleTTS();
        tts->synth = [[AVSpeechSynthesizer alloc] init];
        if (!tts->synth)
        {
            delete tts;
            return nullptr;
        }
        tts->delegate = [[AppleTTSDelegate alloc] initWithContext:context doneCallback:doneCallback];
        if (!tts->delegate)
        {
            [tts->synth release];
            delete tts;
            return nullptr;
        }
        tts->synth.delegate = tts->delegate;

#if TARGET_OS_IPHONE
        // iOS only: play speech through the shared audio session without
        // silencing the game's own audio (or other apps).  Best-effort —
        // a failure here must not fail TTS creation.
        NSError* sessionError = nil;
        AVAudioSession* session = [AVAudioSession sharedInstance];
        [session setCategory:AVAudioSessionCategoryPlayback
                 withOptions:AVAudioSessionCategoryOptionMixWithOthers
                       error:&sessionError];
        if (!sessionError)
            [session setActive:YES error:&sessionError];
        (void)sessionError;
#endif

        return tts;
    }
}

void AppleTTS_Destroy(void* handle)
{
    AppleTTS* tts = static_cast<AppleTTS*>(handle);
    if (!tts)
        return;
    @autoreleasepool
    {
        if (tts->synth)
        {
            [tts->synth stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
            tts->synth.delegate = nil;
            [tts->synth release];
        }
        if (tts->delegate)
            [tts->delegate release];
    }
    delete tts;
}

bool AppleTTS_Speak(void* handle, const char* utf8Text, const char* utteranceId,
                    float rate, float pitch, float volume, const char* languageTag)
{
    AppleTTS* tts = static_cast<AppleTTS*>(handle);
    if (!tts || !tts->synth || !utf8Text || !utf8Text[0])
        return false;
    @autoreleasepool
    {
        NSString* text = [NSString stringWithUTF8String:utf8Text];
        if (!text || [text length] == 0)
            return false;
        AVSpeechUtterance* utterance = [AVSpeechUtterance speechUtteranceWithString:text];
        if (!utterance)
            return false;
        utterance.rate = AppleTTSClampRate(rate);
        utterance.pitchMultiplier = AppleTTSClampPitch(pitch);
        utterance.volume = AppleTTSClampVolume(volume);
        // Voice by BCP-47 language tag; nil falls back to the system
        // default voice for the language (voiceWithLanguage: returns nil
        // for an unknown tag, and a nil voice means "default voice").
        const char* tag = (languageTag && languageTag[0]) ? languageTag : tts->languageTag.c_str();
        NSString* nsTag = [NSString stringWithUTF8String:tag];
        AVSpeechSynthesisVoice* voice = nsTag ? [AVSpeechSynthesisVoice voiceWithLanguage:nsTag] : nil;
        utterance.voice = voice;
        if (utteranceId && utteranceId[0])
        {
            NSString* nsId = [NSString stringWithUTF8String:utteranceId];
            [tts->delegate registerUtterance:utterance withId:nsId];
        }
        [tts->synth speakUtterance:utterance];
        return true;
    }
}

bool AppleTTS_Stop(void* handle)
{
    AppleTTS* tts = static_cast<AppleTTS*>(handle);
    if (!tts || !tts->synth)
        return false;
    @autoreleasepool
    {
        // Immediate: the didCancel callback fires and clears the engine's
        // speaking state through the done callback.
        return [tts->synth stopSpeakingAtBoundary:AVSpeechBoundaryImmediate] ? true : false;
    }
}

bool AppleTTS_Pause(void* handle)
{
    AppleTTS* tts = static_cast<AppleTTS*>(handle);
    if (!tts || !tts->synth)
        return false;
    @autoreleasepool
    {
        return [tts->synth pauseSpeakingAtBoundary:AVSpeechBoundaryImmediate] ? true : false;
    }
}

bool AppleTTS_Continue(void* handle)
{
    AppleTTS* tts = static_cast<AppleTTS*>(handle);
    if (!tts || !tts->synth)
        return false;
    @autoreleasepool
    {
        return [tts->synth continueSpeaking] ? true : false;
    }
}

bool AppleTTS_IsSpeaking(void* handle)
{
    AppleTTS* tts = static_cast<AppleTTS*>(handle);
    if (!tts || !tts->synth)
        return false;
    @autoreleasepool
    {
        return tts->synth.speaking ? true : false;
    }
}

bool AppleTTS_SetLanguage(void* handle, const char* languageTag)
{
    AppleTTS* tts = static_cast<AppleTTS*>(handle);
    if (!tts || !languageTag || !languageTag[0])
        return false;
    @autoreleasepool
    {
        // Accept only a tag the system actually has a voice for — the
        // engine reports IsVoiceAvailable from the same check, so the two
        // stay consistent.  (voiceWithLanguage: is a lookup, not a setter,
        // so an unknown tag would silently fall back to the default voice.)
        NSString* nsTag = [NSString stringWithUTF8String:languageTag];
        if (!nsTag)
            return false;
        if (![AVSpeechSynthesisVoice voiceWithLanguage:nsTag])
            return false;
        tts->languageTag = languageTag;
        return true;
    }
}

char** AppleTTS_GetVoiceTags(void* handle, int* outCount)
{
    if (outCount)
        *outCount = 0;
    AppleTTS* tts = static_cast<AppleTTS*>(handle);
    if (!tts)
        return nullptr;
    @autoreleasepool
    {
        // Collect each distinct language once (several voices — different
        // qualities, same language — share a tag).
        NSMutableArray* seen = [NSMutableArray array];
        NSArray* voices = [AVSpeechSynthesisVoice speechVoices];
        for (AVSpeechSynthesisVoice* voice in voices)
        {
            NSString* language = voice.language;
            if (language && ![seen containsObject:language])
                [seen addObject:language];
        }
        const NSUInteger count = [seen count];
        if (count == 0)
            return nullptr;
        char** tags = static_cast<char**>(std::malloc(sizeof(char*) * count));
        if (!tags)
            return nullptr;
        NSUInteger filled = 0;
        for (NSUInteger i = 0; i < count; ++i)
        {
            NSString* language = [seen objectAtIndex:i];
            const char* utf8 = [language UTF8String];
            char* copy = utf8 ? strdup(utf8) : nullptr;
            if (!copy)
                break;
            tags[filled++] = copy;
        }
        if (filled == 0)
        {
            std::free(tags);
            return nullptr;
        }
        if (outCount)
            *outCount = static_cast<int>(filled);
        return tags;
    }
}

void AppleTTS_FreeVoiceTags(char** tags, int count)
{
    if (!tags)
        return;
    for (int i = 0; i < count; ++i)
        std::free(tags[i]);
    std::free(tags);
}

} // extern "C"

#endif // PLATFORM_IOS || PLATFORM_MACOS
