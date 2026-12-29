#include "cli/commands/env/schema_command.h"

#include "compiler/util/schema_registry.h"

#include <cstdio>
#include <nlohmann/json.hpp>
#include <string>

namespace reflet::cli {

  int runSchemaListCommand(bool as_json) {
    const auto schemas = reflet::compiler::listSchemas();
    if (as_json) {
      nlohmann::json arr = nlohmann::json::array();
      for (const auto& s : schemas) {
        arr.push_back({{"name", s.name}, {"id", s.id}});
      }
      std::printf("%s\n", arr.dump(2).c_str());
      return 0;
    }

    for (const auto& s : schemas) {
      std::printf("%-38.*s %.*s\n", static_cast<int>(s.name.size()), s.name.data(), static_cast<int>(s.id.size()),
                  s.id.data());
    }
    return 0;
  }

  int runSchemaPrintCommand(std::string_view name) {
    const auto text = reflet::compiler::loadSchema(name);
    if (!text) {
      std::fprintf(stderr, "ERROR: Unknown schema '%.*s'. Run `reflet schema list` to inspect available schemas.\n",
                   static_cast<int>(name.size()), name.data());
      return 1;
    }
    std::fwrite(text->data(), 1u, text->size(), stdout);
    if (text->empty() || text->back() != '\n') {
      std::fputc('\n', stdout);
    }
    return 0;
  }

}  // namespace reflet::cli
