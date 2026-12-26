// The setup's window: side bar with the steps, one page each for overview, progress and result.
//
// Standard controls for everything one can operate or read, so that keyboard and screen readers
// work. Only side bar, card, progress bar and the faces of the buttons are painted by hand.
// Colours and dark mode come from ui::Theme, as in ghub-lite itself.
#pragma once

namespace setup {

enum class Outcome { Cancelled, Done, Failed };

// uninstall: remove instead of install. Returns once the window is closed; if the user wants
// ghub-lite started afterwards, that has already happened.
Outcome run_wizard(bool uninstall);

} // namespace setup
