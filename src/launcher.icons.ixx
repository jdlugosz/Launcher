module;

#include "launcher/icon_images.hpp"
#include "launcher/pe_resources.hpp"
#include "launcher/svg_images.hpp"

export module launcher.icons;

// Export names for the same declarations used in the headers build.
export {
#include "launcher/icons.hpp"
}
