#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace hound::dom {

enum class NodeType {
  Document,
  Element,
  Text,
};

struct Node {
  NodeType type = NodeType::Element;
  std::string name;  // element tag name (lowercase) or "#document"
  std::string text;  // text content for Text nodes
  std::vector<std::pair<std::string, std::string>> attributes;
  std::vector<std::unique_ptr<Node>> children;
  Node* parent = nullptr; // non-owning, set by the parser
};

inline Node make_document() {
  return Node{NodeType::Document, "#document", {}, {}, {}};
}

inline Node make_element(std::string name) {
  return Node{NodeType::Element, std::move(name), {}, {}, {}};
}

inline Node make_text(std::string text) {
  return Node{NodeType::Text, "#text", std::move(text), {}, {}};
}

inline std::unique_ptr<Node> make_document_ptr() {
  return std::make_unique<Node>(make_document());
}

inline std::unique_ptr<Node> make_element_ptr(std::string name) {
  return std::make_unique<Node>(make_element(std::move(name)));
}

inline std::unique_ptr<Node> make_text_ptr(std::string text) {
  return std::make_unique<Node>(make_text(std::move(text)));
}

inline const std::string* find_attr(const Node& node, const std::string& key) {
  for (const auto& [k, v] : node.attributes) {
    if (k == key) {
      return &v;
    }
  }
  return nullptr;
}

} // namespace hound::dom
