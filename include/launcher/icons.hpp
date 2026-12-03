#pragma once

#include "launcher/icon_images.hpp"
#include "launcher/pe_resources.hpp"
#include "launcher/svg_images.hpp"

namespace launcher::icons {

using ::launcher::FileIcon;
using ::launcher::IconGroup;
using ::launcher::IconGroupFrame;
using ::launcher::IconGroupInfo;
using ::launcher::IconGroupSelector;
using ::launcher::IconImages;
using ::launcher::IconIndex;
using ::launcher::IconResourceId;
using ::launcher::IconSource;
using ::launcher::PeResourceIcon;
using ::launcher::ResourceIdentifier;
using ::launcher::ShellItemIcon;
using ::launcher::StockIcon;
using ::launcher::TargetResourceIcon;
using ::launcher::enumerate_icon_groups;
using ::launcher::is_svg_image;
using ::launcher::read_pe_resource;
using ::launcher::render_svg_data;
using ::launcher::render_svg_image;
using ::launcher::resolve_icon_path;
using ::launcher::stock_icon_named;
using ::launcher::stock_icon_names;
using ::launcher::stock_icon_file_reference;

} // namespace launcher::icons
