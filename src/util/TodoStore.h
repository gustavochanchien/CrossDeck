#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace todo {

constexpr const char* TODOS_FILE = "/.crossink/todos.json";
constexpr size_t MAX_TODO_ITEMS = 64;
constexpr size_t MAX_TODO_TOMBSTONES = 128;

struct TodoItem {
  std::string id;
  std::string text;
  bool done = false;
  uint8_t priority = 0;  // 0 = normal, 1 = high/starred
  int64_t updatedAt = 0;
};

struct TodoTombstone {
  std::string id;
  int64_t deletedAt = 0;
};

struct TodoList {
  int64_t updatedAt = 0;
  std::vector<TodoItem> items;
  std::vector<TodoTombstone> deleted;
};

struct TodoSummary {
  uint16_t openCount = 0;
  uint16_t doneCount = 0;
  uint16_t highPriorityOpen = 0;
  std::string topOpenText;
};

std::string sanitizeTodoId(const std::string& raw);
void sortItems(std::vector<TodoItem>& items);

bool loadList(TodoList& out);
bool saveList(const TodoList& list);
TodoSummary loadSummary();

// Merge incoming items with existing list using per-item updatedAt timestamps (unless replaceAll == true).
bool syncList(const TodoList& incoming, bool replaceAll, TodoList* outMerged = nullptr);
bool addItem(const std::string& text, uint8_t priority = 0, TodoItem* outCreated = nullptr);
bool toggleDone(const std::string& id);
bool togglePriority(const std::string& id);
bool deleteItem(const std::string& id);
uint16_t clearCompleted();

// Format open tasks as a compact newline checklist suitable for Zero-Wi-Fi QR Export.
std::string formatOpenTasksForQr(const TodoList& list);

}  // namespace todo
