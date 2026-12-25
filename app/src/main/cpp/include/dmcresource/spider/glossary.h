#pragma once

// The names of Info's exact part, in plain words. Nothing of the tree is taken
// away or changed: the words stand after a line, the first time its name comes.

#include <string>
#include <string_view>

namespace dmcresource::spider {

// What a line of the tree is about ("Bone 3", "Width: 256  [...]"); empty when
// it has no words here.
[[nodiscard]] std::string_view field_words(std::string_view line);
// The whole tree (format_inspection_tree) with its words.
[[nodiscard]] std::string explained(std::string_view tree);

}  // namespace dmcresource::spider
