#include "TodoStore.h"

#include "CompactSort.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <PersistableStore.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <map>

namespace todo {
namespace {

int64_t nowEpoch() {
  const time_t t = std::time(nullptr);
  return (t > 0) ? static_cast<int64_t>(t) : 1;
}

std::string trimText(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
  size_t b = s.size();
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
  std::string out = s.substr(a, b - a);
  if (out.size() > 120) out.resize(120);
  return out;
}

constexpr size_t kTodosMaxFileBytes = 32768;

bool todosFilePresent() {
  const std::string bak = std::string(TODOS_FILE) + ".bak";
  return Storage.exists(TODOS_FILE) || Storage.exists(bak.c_str());
}

bool loadListForMutation(TodoList& out) {
  if (loadList(out)) return true;
  if (!todosFilePresent()) {
    out = TodoList{};
    return true;
  }
  return false;
}

}  // namespace

std::string sanitizeTodoId(const std::string& raw) {
  std::string out;
  out.reserve(std::min<size_t>(raw.size(), 32));
  for (const unsigned char uc : raw) {
    if (std::isalnum(uc) || uc == '_' || uc == '-') {
      out.push_back(static_cast<char>(std::tolower(uc)));
    }
    if (out.size() >= 32) break;
  }
  return out.empty() ? "t1" : out;
}

void sortItems(std::vector<TodoItem>& items) {
  compact::stableSort(items.begin(), items.end(), [](const TodoItem& a, const TodoItem& b) {
    if (a.done != b.done) return !a.done;
    if (!a.done && a.priority != b.priority) return a.priority > b.priority;
    return false;
  });
}

bool loadList(TodoList& out) {
  out = TodoList{};
  std::string raw;
  if (!Storage.readFileToString("TODO", TODOS_FILE, kTodosMaxFileBytes, raw) || raw.empty()) {
    return false;
  }
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size()) || !doc.is<JsonObject>()) {
    return false;
  }
  out.updatedAt = doc["updatedAt"] | 0LL;
  if (doc["items"].is<JsonArrayConst>()) {
    for (JsonObjectConst o : doc["items"].as<JsonArrayConst>()) {
      if (out.items.size() >= MAX_TODO_ITEMS) break;
      TodoItem item;
      item.id = sanitizeTodoId(o["id"] | "");
      item.text = trimText(o["text"] | "");
      item.done = o["done"] | false;
      item.priority = static_cast<uint8_t>(std::clamp(o["priority"] | 0, 0, 1));
      item.updatedAt = o["updatedAt"] | out.updatedAt;
      if (item.text.empty()) continue;
      out.items.push_back(std::move(item));
    }
  }
  if (doc["deleted"].is<JsonObjectConst>()) {
    for (JsonPairConst kv : doc["deleted"].as<JsonObjectConst>()) {
      if (out.deleted.size() >= MAX_TODO_TOMBSTONES) break;
      const std::string id = sanitizeTodoId(kv.key().c_str());
      const int64_t ts = kv.value().as<int64_t>();
      if (ts > 0) out.deleted.push_back({id, ts});
    }
  }
  sortItems(out.items);
  return true;
}

bool saveList(const TodoList& list) {
  Storage.ensureDirectoryExists("/.crossink");
  JsonDocument doc;
  doc["updatedAt"] = list.updatedAt > 0 ? list.updatedAt : nowEpoch();
  JsonArray arr = doc["items"].to<JsonArray>();
  size_t count = 0;
  for (const auto& item : list.items) {
    if (count >= MAX_TODO_ITEMS) break;
    if (item.text.empty()) continue;
    JsonObject o = arr.add<JsonObject>();
    o["id"] = item.id;
    o["text"] = item.text;
    o["done"] = item.done;
    if (item.priority > 0) o["priority"] = item.priority;
    o["updatedAt"] = item.updatedAt;
    count++;
  }
  if (!list.deleted.empty()) {
    std::vector<TodoTombstone> sortedDel = list.deleted;
    compact::sort(sortedDel.begin(), sortedDel.end(),
                  [](const TodoTombstone& a, const TodoTombstone& b) { return a.deletedAt > b.deletedAt; });
    JsonObject delObj = doc["deleted"].to<JsonObject>();
    size_t delCount = 0;
    for (const auto& t : sortedDel) {
      if (delCount >= MAX_TODO_TOMBSTONES) break;
      if (t.id.empty() || t.deletedAt <= 0) continue;
      delObj[t.id] = t.deletedAt;
      delCount++;
    }
  }
  if (doc.overflowed()) return false;
  const size_t expectedLen = PersistableStoreBase::measureJsonDoc(doc);
  if (expectedLen == 0 || expectedLen > kTodosMaxFileBytes) return false;
  String encoded;
  PersistableStoreBase::stringifyJson(doc, encoded);
  if (encoded.length() != expectedLen) return false;
  return Storage.writeFile(TODOS_FILE, encoded);
}

TodoSummary loadSummary() {
  TodoSummary sum;
  TodoList list;
  if (!loadList(list)) return sum;
  for (const auto& item : list.items) {
    if (item.done) {
      sum.doneCount++;
    } else {
      sum.openCount++;
      if (item.priority > 0) sum.highPriorityOpen++;
      if (sum.topOpenText.empty()) sum.topOpenText = item.text;
    }
  }
  return sum;
}

bool syncList(const TodoList& incoming, const bool replaceAll, TodoList* outMerged) {
  TodoList result;
  const int64_t ts = std::max(nowEpoch(), incoming.updatedAt);
  result.updatedAt = ts;

  TodoList local;
  if (!loadListForMutation(local)) return false;

  std::map<std::string, int64_t> deletedById;
  for (const auto& t : local.deleted) {
    if (t.deletedAt > 0) deletedById[sanitizeTodoId(t.id)] = std::max(deletedById[sanitizeTodoId(t.id)], t.deletedAt);
  }
  for (const auto& t : incoming.deleted) {
    if (t.deletedAt > 0) deletedById[sanitizeTodoId(t.id)] = std::max(deletedById[sanitizeTodoId(t.id)], t.deletedAt);
  }

  if (replaceAll) {
    std::map<std::string, bool> incomingIds;
    for (const auto& rawItem : incoming.items) {
      if (result.items.size() >= MAX_TODO_ITEMS) break;
      TodoItem clean = rawItem;
      clean.text = trimText(clean.text);
      if (clean.text.empty()) continue;
      clean.id = sanitizeTodoId(clean.id);
      if (clean.updatedAt <= 0) clean.updatedAt = ts;
      const auto delIt = deletedById.find(clean.id);
      if (delIt != deletedById.end() && delIt->second >= clean.updatedAt) continue;
      incomingIds[clean.id] = true;
      result.items.push_back(std::move(clean));
    }
    for (const auto& oldItem : local.items) {
      if (incomingIds.find(oldItem.id) == incomingIds.end()) {
        deletedById[oldItem.id] = std::max(deletedById[oldItem.id], ts);
      }
    }
  } else {
    std::map<std::string, TodoItem> byId;
    std::vector<std::string> order;
    for (const auto& item : local.items) {
      byId[item.id] = item;
      order.push_back(item.id);
    }
    for (const auto& rawItem : incoming.items) {
      TodoItem clean = rawItem;
      clean.text = trimText(clean.text);
      if (clean.text.empty()) continue;
      clean.id = sanitizeTodoId(clean.id);
      if (clean.updatedAt <= 0) clean.updatedAt = ts;
      auto it = byId.find(clean.id);
      if (it == byId.end()) {
        byId[clean.id] = clean;
        order.push_back(clean.id);
      } else if (clean.updatedAt >= it->second.updatedAt) {
        it->second = clean;
      }
    }
    for (const auto& id : order) {
      if (result.items.size() >= MAX_TODO_ITEMS) break;
      const auto& item = byId[id];
      const auto delIt = deletedById.find(id);
      if (delIt != deletedById.end() && delIt->second >= item.updatedAt) continue;
      result.items.push_back(item);
    }
  }

  for (const auto& kv : deletedById) {
    result.deleted.push_back({kv.first, kv.second});
  }

  sortItems(result.items);
  const bool ok = saveList(result);
  if (ok && outMerged) *outMerged = std::move(result);
  return ok;
}

bool addItem(const std::string& text, const uint8_t priority, TodoItem* outCreated) {
  const std::string cleanText = trimText(text);
  if (cleanText.empty()) return false;
  TodoList list;
  if (!loadListForMutation(list)) return false;
  if (list.items.size() >= MAX_TODO_ITEMS) return false;

  const int64_t ts = nowEpoch();
  char idBuf[32];
  std::snprintf(idBuf, sizeof(idBuf), "t_%lld_%u", static_cast<long long>(ts),
                static_cast<unsigned>(list.items.size() + 1));

  TodoItem item;
  item.id = idBuf;
  item.text = cleanText;
  item.done = false;
  item.priority = priority > 0 ? 1 : 0;
  item.updatedAt = ts;

  list.items.push_back(item);
  list.updatedAt = ts;
  sortItems(list.items);
  const bool ok = saveList(list);
  if (ok && outCreated) *outCreated = item;
  return ok;
}

bool toggleDone(const std::string& rawId) {
  const std::string id = sanitizeTodoId(rawId);
  TodoList list;
  if (!loadList(list)) return false;
  const int64_t ts = nowEpoch();
  bool found = false;
  for (auto& item : list.items) {
    if (item.id == id) {
      item.done = !item.done;
      item.updatedAt = ts;
      found = true;
      break;
    }
  }
  if (!found) return false;
  list.updatedAt = ts;
  sortItems(list.items);
  return saveList(list);
}

bool togglePriority(const std::string& rawId) {
  const std::string id = sanitizeTodoId(rawId);
  TodoList list;
  if (!loadList(list)) return false;
  const int64_t ts = nowEpoch();
  bool found = false;
  for (auto& item : list.items) {
    if (item.id == id) {
      item.priority = item.priority ? 0 : 1;
      item.updatedAt = ts;
      found = true;
      break;
    }
  }
  if (!found) return false;
  list.updatedAt = ts;
  sortItems(list.items);
  return saveList(list);
}

bool deleteItem(const std::string& rawId) {
  const std::string id = sanitizeTodoId(rawId);
  TodoList list;
  if (!loadList(list)) return false;
  const size_t before = list.items.size();
  list.items.erase(std::remove_if(list.items.begin(), list.items.end(), [&](const TodoItem& i) { return i.id == id; }),
                   list.items.end());
  if (list.items.size() == before) return false;
  const int64_t ts = nowEpoch();
  list.updatedAt = ts;
  list.deleted.push_back({id, ts});
  return saveList(list);
}

uint16_t clearCompleted() {
  TodoList list;
  if (!loadList(list)) return 0;
  const int64_t ts = nowEpoch();
  uint16_t removed = 0;
  for (const auto& i : list.items) {
    if (i.done) {
      list.deleted.push_back({i.id, ts});
      removed++;
    }
  }
  list.items.erase(std::remove_if(list.items.begin(), list.items.end(), [](const TodoItem& i) { return i.done; }),
                   list.items.end());
  if (removed > 0) {
    list.updatedAt = ts;
    saveList(list);
  }
  return removed;
}

std::string formatOpenTasksForQr(const TodoList& list) {
  std::string out;
  for (const auto& item : list.items) {
    if (item.done) continue;
    if (!out.empty()) out.push_back('\n');
    out += item.priority ? "[!] " : "[ ] ";
    out += item.text;
  }
  return out.empty() ? "All tasks completed!" : out;
}

}  // namespace todo
