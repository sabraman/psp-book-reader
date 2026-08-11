#include "input_handler.h"

#include <cstdlib>
#include <iostream>

namespace {

void Expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
  }
}

SDL_Event KeyEvent(Uint32 type, SDL_Keycode key) {
  SDL_Event event;
  SDL_zero(event);
  event.type = type;
  event.key.type = type;
  event.key.keysym.sym = key;
  return event;
}

void TestEdgesAreNonConsumingAndAliased() {
  InputHandler input;
  input.Update(0);
  input.ProcessEvent(KeyEvent(SDL_KEYDOWN, SDLK_RIGHT));

  Expect(input.RightPressed(), "right edge should be visible");
  Expect(input.RightPressed(), "right edge must not be consumed");
  Expect(input.NextPage(), "right edge should also be visible through alias");
  Expect(input.GetSnapshot().Pressed(InputHandler::BTN_RIGHT),
         "snapshot should retain the pressed edge");
}

void TestRepeatHasDelayAndNoBacklogBurst() {
  InputHandler input(InputHandler::RepeatConfig(100, 20));
  input.Update(0);
  input.ProcessEvent(KeyEvent(SDL_KEYDOWN, SDLK_RIGHT));

  input.Update(99);
  Expect(!input.RightPressed(), "repeat must wait for initial delay");
  input.Update(100);
  Expect(input.RightPressed(), "first repeat should fire at the delay");
  Expect(input.GetSnapshot().Repeated(InputHandler::BTN_RIGHT),
         "repeat bit should be present in the snapshot");

  // A stalled frame produces one bounded repeat and schedules from now,
  // rather than replaying all elapsed intervals.
  input.Update(1000);
  Expect(input.RightPressed(), "stalled frame should produce one repeat");
  input.Update(1001);
  Expect(!input.RightPressed(), "repeat backlog must not burst next frame");
  input.Update(1020);
  Expect(input.RightPressed(), "next repeat should use the new schedule");
}

void TestDiscreteButtonsDoNotRepeat() {
  InputHandler input(InputHandler::RepeatConfig(0, 0));
  input.Update(0);
  input.ProcessEvent(KeyEvent(SDL_KEYDOWN, SDLK_e));
  Expect(input.CirclePressed(), "circle edge should be visible");
  Expect(!input.NextPage(),
         "circle should remain separate from the page-forward alias");
  input.Update(1);
  Expect(!input.CirclePressed(),
         "circle should remain edge-only even with zero repeat timing");
}

void TestReleaseAndFocusLossClearHeldState() {
  InputHandler input;
  input.Update(0);
  input.ProcessEvent(KeyEvent(SDL_KEYDOWN, SDLK_RIGHT));
  Expect(input.HasActiveInput(), "held input should be active");

  input.ProcessEvent(KeyEvent(SDL_KEYUP, SDLK_RIGHT));
  Expect(!input.HasActiveInput(), "key release should clear held state");
  Expect(input.GetSnapshot().Released(InputHandler::BTN_RIGHT),
         "key release should be observable");

  input.Update(1);
  input.ProcessEvent(KeyEvent(SDL_KEYDOWN, SDLK_RIGHT));
  SDL_Event focusLost;
  SDL_zero(focusLost);
  focusLost.type = SDL_WINDOWEVENT;
  focusLost.window.type = SDL_WINDOWEVENT;
  focusLost.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
  input.ProcessEvent(focusLost);
  Expect(!input.HasActiveInput(), "focus loss must not leave a stuck key");
}

} // namespace

int main() {
  TestEdgesAreNonConsumingAndAliased();
  TestRepeatHasDelayAndNoBacklogBurst();
  TestDiscreteButtonsDoNotRepeat();
  TestReleaseAndFocusLossClearHeldState();
  std::cout << "input handler tests passed\n";
  return 0;
}
