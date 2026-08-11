#pragma once

#include <SDL2/SDL.h>

#include <stdint.h>

// A read-only view of the normalized input state for one frame.  InputHandler
// owns the snapshot and replaces it at the next Update() call; query methods
// never consume bits, so aliases can safely inspect the same physical action.
struct InputSnapshot {
  bool Held(uint32_t bit) const { return (heldButtons & bit) != 0; }
  bool Pressed(uint32_t bit) const { return (pressedButtons & bit) != 0; }
  bool Released(uint32_t bit) const { return (releasedButtons & bit) != 0; }
  bool Repeated(uint32_t bit) const { return (repeatedButtons & bit) != 0; }
  bool PressedOrRepeated(uint32_t bit) const {
    return Pressed(bit) || Repeated(bit);
  }

  uint32_t HeldMask() const { return heldButtons; }
  uint32_t PressedMask() const { return pressedButtons; }
  uint32_t ReleasedMask() const { return releasedButtons; }
  uint32_t RepeatedMask() const { return repeatedButtons; }

private:
  friend class InputHandler;

  InputSnapshot()
      : heldButtons(0), pressedButtons(0), releasedButtons(0),
        repeatedButtons(0) {}

  uint32_t heldButtons;
  uint32_t pressedButtons;
  uint32_t releasedButtons;
  uint32_t repeatedButtons;
};

class InputHandler {
public:
  // Repeat is deliberately time based rather than SDL-key-repeat based.  A
  // frame can publish at most one repeat bit per held button, and a late frame
  // never replays a backlog of missed repeats.
  struct RepeatConfig {
    uint32_t initialDelayMs;
    uint32_t intervalMs;

    RepeatConfig(uint32_t initialDelay = 350, uint32_t interval = 90)
        : initialDelayMs(initialDelay), intervalMs(interval) {}
  };

  InputHandler();
  explicit InputHandler(const RepeatConfig &repeatConfig);
  ~InputHandler();

  // Call once at the beginning of a frame, then feed all SDL events for that
  // frame through ProcessEvent(), and finally read the snapshot/actions.
  void Update();

  // Deterministic-clock overload for host tests and callers with their own
  // monotonic frame clock.  Ticks use SDL's uint32_t wraparound semantics.
  void Update(uint32_t nowTicks);

  // const is source-compatible with existing SDL_Event lvalues and prevents
  // the normalizer from modifying the raw event.
  void ProcessEvent(const SDL_Event &event);
  // Keep the original non-const call shape available to older callers.
  void ProcessEvent(SDL_Event &event) {
    ProcessEvent(static_cast<const SDL_Event &>(event));
  }

  const InputSnapshot &GetSnapshot() const { return frameSnapshot; }
  const InputSnapshot &Snapshot() const { return frameSnapshot; }

  void SetRepeatConfig(const RepeatConfig &repeatConfig);
  RepeatConfig GetRepeatConfig() const { return repeatConfig; }

  // Clears held state, repeat timers, and the current frame snapshot.  This
  // is useful when SDL reports focus loss or when a screen is re-entered.
  void Reset();

  bool HasActiveInput() const;

  // Compatibility actions.  These retain the existing PSP-style names, but
  // no longer consume a press.  Directional and shoulder actions include one
  // bounded repeat when held; discrete buttons remain edge-only.  Page aliases
  // deliberately leave Circle and Square independent for TATE/bookmarks.
  bool NextPage() const;
  bool PrevPage() const;
  bool Exit() const;
  bool TrianglePressed() const;
  bool CirclePressed() const;
  bool SelectPressed() const;
  bool UpPressed() const;
  bool DownPressed() const;
  bool CrossPressed() const;
  bool SquarePressed() const;
  bool StartPressed() const;
  bool LTriggerPressed() const;
  bool RTriggerPressed() const;
  bool LeftPressed() const;
  bool RightPressed() const;

  // Manual mapping for SDL buttons to our logical PSP button mask.
  enum {
    BTN_UP = 0x0001,
    BTN_DOWN = 0x0002,
    BTN_LEFT = 0x0004,
    BTN_RIGHT = 0x0008,
    BTN_TRIANGLE = 0x0010,
    BTN_CIRCLE = 0x0020,
    BTN_CROSS = 0x0040,
    BTN_SQUARE = 0x0080,
    BTN_L = 0x0100,
    BTN_R = 0x0200,
    BTN_START = 0x0400,
    BTN_SELECT = 0x0800
  };

private:
  enum { kButtonCount = 12 };

  static uint32_t MapEventToButton(const SDL_Event &event, bool *isDown);
  static bool IsRepeatable(uint32_t bit);
  static bool IsDue(uint32_t nowTicks, uint32_t deadlineTicks);

  void AdvanceRepeatState();
  void ClearHeldState();
  void SetButtonState(uint32_t bit, bool down);
  bool IsPressed(uint32_t bit) const;

  uint32_t currentButtons;
  uint32_t previousButtons;
  uint32_t nextRepeatTicks[kButtonCount];
  uint32_t frameTicks;
  bool hasFrameClock;
  RepeatConfig repeatConfig;
  InputSnapshot frameSnapshot;
};
