#pragma once
namespace input {
// Main thread (Switch host loop): read the controllers, show a pending software keyboard.
void update();
// True while the touch cursor should be drawn over the GamePad image.
bool drc_cursor(float& tx, float& ty);
void stop_rumble();  // the motors still (the host loop ends)
}
