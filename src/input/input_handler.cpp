#include "input_handler.h"

#include <string.h>

namespace {

const uint32_t kRepeatableButtons = InputHandler::BTN_UP |
                                    InputHandler::BTN_DOWN |
                                    InputHandler::BTN_LEFT |
                                    InputHandler::BTN_RIGHT |
                                    InputHandler::BTN_L | InputHandler::BTN_R;

int ButtonIndex(uint32_t bit) {
  switch (bit) {
  case InputHandler::BTN_UP:
    return 0;
  case InputHandler::BTN_DOWN:
    return 1;
  case InputHandler::BTN_LEFT:
    return 2;
  case InputHandler::BTN_RIGHT:
    return 3;
  case InputHandler::BTN_TRIANGLE:
    return 4;
  case InputHandler::BTN_CIRCLE:
    return 5;
  case InputHandler::BTN_CROSS:
    return 6;
  case InputHandler::BTN_SQUARE:
    return 7;
  case InputHandler::BTN_L:
    return 8;
  case InputHandler::BTN_R:
    return 9;
  case InputHandler::BTN_START:
    return 10;
  case InputHandler::BTN_SELECT:
    return 11;
  default:
    return -1;
  }
}

} // namespace

InputHandler::InputHandler()
    : InputHandler(RepeatConfig()) {}

InputHandler::InputHandler(const RepeatConfig &config)
    : currentButtons(0), previousButtons(0), frameTicks(0),
      hasFrameClock(false), repeatConfig(config), frameSnapshot() {
  memset(nextRepeatTicks, 0, sizeof(nextRepeatTicks));
  SetRepeatConfig(config);
}

InputHandler::~InputHandler() {}

void InputHandler::Update() { Update(SDL_GetTicks()); }

void InputHandler::Update(uint32_t nowTicks) {
  previousButtons = currentButtons;
  frameTicks = nowTicks;
  hasFrameClock = true;
  frameSnapshot = InputSnapshot();
  AdvanceRepeatState();
}

void InputHandler::SetRepeatConfig(const RepeatConfig &config) {
  repeatConfig = config;
  // A zero interval is valid and means at most one repeat every Update().
  // It is intentionally not expanded into a catch-up loop.
  for (int i = 0; i < kButtonCount; ++i) {
    if (currentButtons & (1u << i))
      nextRepeatTicks[i] = frameTicks + repeatConfig.initialDelayMs;
  }
}

void InputHandler::Reset() {
  currentButtons = 0;
  previousButtons = 0;
  frameTicks = 0;
  hasFrameClock = false;
  memset(nextRepeatTicks, 0, sizeof(nextRepeatTicks));
  frameSnapshot = InputSnapshot();
}

bool InputHandler::HasActiveInput() const { return currentButtons != 0; }

void InputHandler::ProcessEvent(const SDL_Event &event) {
  if (event.type == SDL_WINDOWEVENT &&
      (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
       event.window.event == SDL_WINDOWEVENT_HIDDEN)) {
    ClearHeldState();
    return;
  }

  bool isDown = false;
  const uint32_t bit = MapEventToButton(event, &isDown);
  if (bit == 0)
    return;

  if (!hasFrameClock) {
    frameTicks = SDL_GetTicks();
    hasFrameClock = true;
  }
  SetButtonState(bit, isDown);
}

uint32_t InputHandler::MapEventToButton(const SDL_Event &event, bool *isDown) {
  if (!isDown)
    return 0;

  *isDown = false;
  uint32_t bit = 0;

  if (event.type == SDL_CONTROLLERBUTTONDOWN ||
      event.type == SDL_CONTROLLERBUTTONUP) {
    *isDown = event.type == SDL_CONTROLLERBUTTONDOWN;
    switch (event.cbutton.button) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP:
      bit = BTN_UP;
      break;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
      bit = BTN_DOWN;
      break;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
      bit = BTN_LEFT;
      break;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
      bit = BTN_RIGHT;
      break;
    case SDL_CONTROLLER_BUTTON_A:
      bit = BTN_CROSS;
      break;
    case SDL_CONTROLLER_BUTTON_B:
      bit = BTN_CIRCLE;
      break;
    case SDL_CONTROLLER_BUTTON_X:
      bit = BTN_SQUARE;
      break;
    case SDL_CONTROLLER_BUTTON_Y:
      bit = BTN_TRIANGLE;
      break;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
      bit = BTN_L;
      break;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
      bit = BTN_R;
      break;
    case SDL_CONTROLLER_BUTTON_START:
      bit = BTN_START;
      break;
    case SDL_CONTROLLER_BUTTON_BACK:
      bit = BTN_SELECT;
      break;
    }
  } else if (event.type == SDL_JOYBUTTONDOWN ||
             event.type == SDL_JOYBUTTONUP) {
    *isDown = event.type == SDL_JOYBUTTONDOWN;
    switch (event.jbutton.button) {
    case 0:
      bit = BTN_TRIANGLE;
      break;
    case 1:
      bit = BTN_CIRCLE;
      break;
    case 2:
      bit = BTN_CROSS;
      break;
    case 3:
      bit = BTN_SQUARE;
      break;
    case 4:
      bit = BTN_L;
      break;
    case 5:
      bit = BTN_R;
      break;
    case 6:
      bit = BTN_DOWN;
      break;
    case 7:
      bit = BTN_LEFT;
      break;
    case 8:
      bit = BTN_UP;
      break;
    case 9:
      bit = BTN_RIGHT;
      break;
    case 10:
      bit = BTN_SELECT;
      break;
    case 11:
      bit = BTN_START;
      break;
    }
  } else if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
    *isDown = event.type == SDL_KEYDOWN;
    switch (event.key.keysym.sym) {
    case SDLK_UP:
      bit = BTN_UP;
      break;
    case SDLK_DOWN:
      bit = BTN_DOWN;
      break;
    case SDLK_LEFT:
      bit = BTN_LEFT;
      break;
    case SDLK_RIGHT:
      bit = BTN_RIGHT;
      break;
    case SDLK_RETURN:
      bit = BTN_START;
      break;
    case SDLK_ESCAPE:
      bit = BTN_SELECT;
      break;
    case SDLK_SPACE:
      bit = BTN_CROSS;
      break;
    case SDLK_q:
      bit = BTN_SQUARE;
      break;
    case SDLK_w:
      bit = BTN_TRIANGLE;
      break;
    case SDLK_e:
      bit = BTN_CIRCLE;
      break;
    case SDLK_a:
      bit = BTN_L;
      break;
    case SDLK_s:
      bit = BTN_R;
      break;
    }
  }

  return bit;
}

void InputHandler::SetButtonState(uint32_t bit, bool down) {
  const int index = ButtonIndex(bit);
  if (index < 0)
    return;

  if (down) {
    if ((currentButtons & bit) == 0) {
      currentButtons |= bit;
      frameSnapshot.heldButtons |= bit;
      frameSnapshot.pressedButtons |= bit;
      nextRepeatTicks[index] = frameTicks + repeatConfig.initialDelayMs;
    }
    return;
  }

  if (currentButtons & bit) {
    currentButtons &= ~bit;
    frameSnapshot.heldButtons &= ~bit;
    frameSnapshot.releasedButtons |= bit;
  }
  nextRepeatTicks[index] = 0;
}

void InputHandler::AdvanceRepeatState() {
  frameSnapshot.heldButtons = currentButtons;

  for (int i = 0; i < kButtonCount; ++i) {
    const uint32_t bit = 1u << i;
    if ((currentButtons & bit) == 0 || !IsRepeatable(bit))
      continue;

    if (IsDue(frameTicks, nextRepeatTicks[i])) {
      frameSnapshot.repeatedButtons |= bit;
      // Schedule from the current frame, not from the old deadline.  This
      // prevents a long/stalled frame from producing a burst of page turns.
      nextRepeatTicks[i] = frameTicks + repeatConfig.intervalMs;
    }
  }
}

void InputHandler::ClearHeldState() {
  frameSnapshot.releasedButtons |= currentButtons;
  currentButtons = 0;
  frameSnapshot.heldButtons = 0;
  memset(nextRepeatTicks, 0, sizeof(nextRepeatTicks));
}

bool InputHandler::IsRepeatable(uint32_t bit) {
  return (kRepeatableButtons & bit) != 0;
}

bool InputHandler::IsDue(uint32_t nowTicks, uint32_t deadlineTicks) {
  return static_cast<uint32_t>(nowTicks - deadlineTicks) < 0x80000000u;
}

bool InputHandler::IsPressed(uint32_t bit) const {
  return frameSnapshot.Pressed(bit) ||
         (IsRepeatable(bit) && frameSnapshot.Repeated(bit));
}

bool InputHandler::NextPage() const {
  return IsPressed(BTN_RIGHT) || IsPressed(BTN_R);
}

bool InputHandler::PrevPage() const {
  return IsPressed(BTN_LEFT) || IsPressed(BTN_L);
}

bool InputHandler::Exit() const { return IsPressed(BTN_START); }
bool InputHandler::TrianglePressed() const { return IsPressed(BTN_TRIANGLE); }
bool InputHandler::CirclePressed() const { return IsPressed(BTN_CIRCLE); }
bool InputHandler::SelectPressed() const { return IsPressed(BTN_SELECT); }
bool InputHandler::UpPressed() const { return IsPressed(BTN_UP); }
bool InputHandler::DownPressed() const { return IsPressed(BTN_DOWN); }
bool InputHandler::CrossPressed() const { return IsPressed(BTN_CROSS); }
bool InputHandler::SquarePressed() const { return IsPressed(BTN_SQUARE); }
bool InputHandler::StartPressed() const { return IsPressed(BTN_START); }
bool InputHandler::LTriggerPressed() const { return IsPressed(BTN_L); }
bool InputHandler::RTriggerPressed() const { return IsPressed(BTN_R); }
bool InputHandler::LeftPressed() const { return IsPressed(BTN_LEFT); }
bool InputHandler::RightPressed() const { return IsPressed(BTN_RIGHT); }
