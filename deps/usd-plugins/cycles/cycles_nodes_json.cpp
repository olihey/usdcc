/* Writes Cycles' shader node types as JSON, for the Material Editor's Cycles nodes
 * (docs/CYCLES_NODES.md section 3).
 *
 *     usdcc_cycles_nodes <file.json>
 *
 * deps/usd-plugins/cycles.py builds this inside Cycles' own build, linked as hdCycles
 * is, runs it, and turns the JSON into cycles_shaders.usda with tools/cycles_shaders.py.
 * Every node type of kind SHADER, with each input's and output's name, UI name, type,
 * flags, default and enum values, as ccl::NodeType has them. What to leave out, and how
 * the names and types become USD ones, is the Python's business. */

#include "graph/node_enum.h"
#include "graph/node_type.h"
#include "scene/shader_nodes.h"
#include "util/transform.h"
#include "util/types.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace ccl;

namespace {

std::string quoted(const std::string &text)
{
  std::string out = "\"";
  for (const char c : text) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char escaped[8];
          std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
          out += escaped;
        }
        else {
          out += c;
        }
    }
  }
  return out + "\"";
}

std::string number(const double value)
{
  if (std::isnan(value)) {
    return "null";
  }
  if (std::isinf(value)) {
    return value > 0 ? "1e308" : "-1e308";
  }
  char text[64];
  std::snprintf(text, sizeof(text), "%.9g", value);
  return text;
}

std::string numbers(std::initializer_list<double> values)
{
  std::string out = "[";
  bool first = true;
  for (const double value : values) {
    out += (first ? "" : ", ") + number(value);
    first = false;
  }
  return out + "]";
}

/* The default as JSON, or "null" where there's none to give (arrays, nodes, closures). */
std::string default_of(const SocketType &socket)
{
  const void *value = socket.default_value;
  if (value == nullptr) {
    return "null";
  }
  switch (socket.type) {
    case SocketType::BOOLEAN:
      return *static_cast<const bool *>(value) ? "true" : "false";
    case SocketType::FLOAT:
      return number(*static_cast<const float *>(value));
    case SocketType::INT:
      return std::to_string(*static_cast<const int *>(value));
    case SocketType::UINT:
      return std::to_string(*static_cast<const uint *>(value));
    case SocketType::COLOR:
    case SocketType::VECTOR:
    case SocketType::POINT:
    case SocketType::NORMAL: {
      const float3 v = *static_cast<const float3 *>(value);
      return numbers({v.x, v.y, v.z});
    }
    case SocketType::POINT2: {
      const float2 v = *static_cast<const float2 *>(value);
      return numbers({v.x, v.y});
    }
    case SocketType::STRING:
      return quoted(static_cast<const ustring *>(value)->string());
    case SocketType::ENUM: {
      const int v = *static_cast<const int *>(value);
      if (socket.enum_values && socket.enum_values->exists(v)) {
        return quoted((*socket.enum_values)[v].string());
      }
      return "null";
    }
    case SocketType::TRANSFORM: {
      const Transform &t = *static_cast<const Transform *>(value);
      /* Row-major, three rows of four; the last row of a 4x4 is (0, 0, 0, 1). */
      return "[" + numbers({t.x.x, t.x.y, t.x.z, t.x.w}) + ", " + numbers({t.y.x, t.y.y, t.y.z, t.y.w}) +
             ", " + numbers({t.z.x, t.z.y, t.z.z, t.z.w}) + "]";
    }
    default:
      return "null";
  }
}

std::string enum_of(const SocketType &socket)
{
  if (socket.type != SocketType::ENUM || socket.enum_values == nullptr) {
    return "null";
  }
  std::vector<std::pair<int, std::string>> values;
  for (const auto &[name, value] : *socket.enum_values) {
    values.emplace_back(value, name.string());
  }
  std::sort(values.begin(), values.end());
  std::string out = "[";
  bool first = true;
  for (const auto &[value, name] : values) {
    out += (first ? "[" : ", [") + quoted(name) + ", " + std::to_string(value) + "]";
    first = false;
  }
  return out + "]";
}

std::string socket_json(const SocketType &socket, const bool input)
{
  std::ostringstream out;
  out << "{\"name\": " << quoted(socket.name.string()) << ", \"ui_name\": " << quoted(socket.ui_name.string())
      << ", \"type\": " << quoted(SocketType::type_name(socket.type).string());
  if (input) {
    out << ", \"flags\": " << socket.flags << ", \"default\": " << default_of(socket)
        << ", \"enum\": " << enum_of(socket);
  }
  out << "}";
  return out.str();
}

}  // namespace

int main(int argc, char **argv)
{
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <file.json>\n", argv[0]);
    return 2;
  }
  /* The node types register themselves from static initialisers in shader_nodes.cpp. A
   * static library's object file that nothing uses isn't linked, and its types would be
   * missing: this uses it. */
  if (PrincipledBsdfNode::get_node_type() == nullptr) {
    std::fprintf(stderr, "Cycles has no principled_bsdf node type\n");
    return 1;
  }

  std::vector<std::string> names;
  for (const ustring &name : NodeType::type_names()) {
    const NodeType *type = NodeType::find(name);
    if (type && type->type == NodeType::SHADER) {
      names.push_back(name.string());
    }
  }
  std::sort(names.begin(), names.end());

  std::ostringstream out;
  out << "{\n  \"format\": 1,\n  \"flags\": {\"LINKABLE\": " << SocketType::LINKABLE
      << ", \"INTERNAL\": " << SocketType::INTERNAL << ", \"LINK_TEXTURE_GENERATED\": " << SocketType::LINK_TEXTURE_GENERATED
      << ", \"LINK_TEXTURE_NORMAL\": " << SocketType::LINK_TEXTURE_NORMAL
      << ", \"LINK_TEXTURE_UV\": " << SocketType::LINK_TEXTURE_UV
      << ", \"LINK_TEXTURE_INCOMING\": " << SocketType::LINK_TEXTURE_INCOMING
      << ", \"LINK_INCOMING\": " << SocketType::LINK_INCOMING << ", \"LINK_NORMAL\": " << SocketType::LINK_NORMAL
      << ", \"LINK_POSITION\": " << SocketType::LINK_POSITION << ", \"LINK_TANGENT\": " << SocketType::LINK_TANGENT
      << "},\n  \"nodes\": [";
  bool first_node = true;
  for (const std::string &name : names) {
    const NodeType *type = NodeType::find(ustring(name));
    out << (first_node ? "\n" : ",\n") << "    {\"name\": " << quoted(name) << ",\n     \"inputs\": [";
    first_node = false;
    bool first = true;
    for (const SocketType &socket : type->inputs) {
      out << (first ? "\n       " : ",\n       ") << socket_json(socket, true);
      first = false;
    }
    out << "],\n     \"outputs\": [";
    first = true;
    for (const SocketType &socket : type->outputs) {
      out << (first ? "\n       " : ",\n       ") << socket_json(socket, false);
      first = false;
    }
    out << "]}";
  }
  out << "\n  ]\n}\n";

  FILE *file = std::fopen(argv[1], "wb");
  if (file == nullptr) {
    std::fprintf(stderr, "Can't write %s\n", argv[1]);
    return 1;
  }
  const std::string text = out.str();
  const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
  std::fclose(file);
  if (!written) {
    std::fprintf(stderr, "Couldn't write all of %s\n", argv[1]);
    return 1;
  }
  std::printf("%zu Cycles shader node types written to %s\n", names.size(), argv[1]);
  return 0;
}
