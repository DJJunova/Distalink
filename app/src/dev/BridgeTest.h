#pragma once

namespace psr {

/// Development aid (--bridge-test): a script run inside the real interface that
/// calls the host through the real bridge, one command after the other, and
/// reports what came back with the "dev.report" command. It checks that every
/// command handler understands what the page sends, end to end.
extern const wchar_t kBridgeTestScript[];

} // namespace psr
