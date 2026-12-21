// MasterGain.h - the Master Volume on Linux / Android.  Windows sets the OS endpoint volume; here every miniaudio output applies this gain itself.
#pragma once
#include <atomic>

inline std::atomic<float> g_cpgeMasterGain{ 1.0f };     // 0..1, written by ApplySystemMasterVolume, read by each audio output
