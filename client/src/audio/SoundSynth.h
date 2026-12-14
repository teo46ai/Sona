#pragma once
// =============================================================================
//  Notification sounds: all synthesized at run time (no sound file, no copyright).
//  Themes: Soft (bell), Modern (marimba), Crystal (FM glass bell), Drop (water drop), Classic (beep)
// =============================================================================

#include <cstdint>
#include <vector>

namespace sound {

enum class Event { Join, Leave, Mute, Unmute, Connect, Disconnect, StreamStart, Message, Mention };
enum class Theme { Soft = 0, Modern = 1, Crystal = 2, Drop = 3, Classic = 4 };
constexpr int kThemeCount = 5;

// 48 kHz, stereo, interleaved (L,R,L,R...). gain: 0..1
std::vector<float> synthesize(Event e, Theme t, float gain);

// ---- Soft sound library ("Soft sounds" in the notification sound picker)
struct SoftSound {
    const char* key;     // persistent id ("soft:<key>" in settings)
    const char* title;   // display name
};
const std::vector<SoftSound>& softCatalog();
// index: order of softCatalog(). Peak ≈0.32, 48 kHz stereo
std::vector<float> synthesizeSoft(int index);

} // namespace sound
