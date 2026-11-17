#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace shim::text_input {
// One explicit native prompt at a time. Never infer text focus from polling.
bool begin_prompt();
void cancel_prompt();
// Verified original text-widget close/destruction: discard all pending keys,
// including the current latch. No further keyboard poll is required to release
// it; controller quarantine still waits for a subsequent neutral observation.
void end_context();
// Accept <=256 UTF16 units and <=256 requested backspaces, atomically. Valid
// surrogate pairs form one packet; malformed input leaves the prompt active.
bool submit(std::u16string_view text,size_t backspaces,std::string& error);
// Queue a real Return/Escape key after preceding text, with its own release.
bool send_control(uint32_t vk,std::string& error);
bool blocks_gamepad();
bool pending(); // Prompt/typing/control phases, excluding the release quarantine.
void observe_controller_neutral(bool neutral);
// The only advancing operation. A foreground snapshot emits one down/up phase;
// loss of focus pauses pending phases and exposes no synthetic key as held.
void poll_keyboard(uint8_t* state,bool foreground=true);
// Return true when a synthetic state overrides this VK; output is SHORT-style
// 0x8000 while down. Queries do not advance, release or consume packets.
bool virtual_key_state(uint32_t vk,uint32_t& state);
// Handles VK_PACKET and queued Backspace/Return/Escape up/down translation.
// Returns true when handled; count is 0/1/2. A pair is never partly written.
bool unicode_packet(uint32_t vk,uint32_t scan,const uint8_t* key_state,
                    char16_t* output,int capacity,int& count);
}
