#include <HalStorage.h>
#include <gtest/gtest.h>

#include <string>

#include "FavoriteBooksStore.h"

namespace {
constexpr char kFile[] = "/.crosspoint/favorites.json";
constexpr char kBackup[] = "/.crosspoint/favorites.json.bak";

void addBookFile(const std::string& path) { fake_sd::files[path] = "book"; }

class FavoriteBooksStoreTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fake_sd::reset();
    FAVORITE_BOOKS.releaseMemory();
  }
  void TearDown() override { FAVORITE_BOOKS.releaseMemory(); }

  // Drops the in-memory list so the next call reads the card again, as after a reboot.
  static void reload() {
    FAVORITE_BOOKS.releaseMemory();
    FAVORITE_BOOKS.ensureLoaded();
  }
};
}  // namespace

TEST_F(FavoriteBooksStoreTest, MissingFileStartsEmpty) {
  FAVORITE_BOOKS.ensureLoaded();
  EXPECT_TRUE(FAVORITE_BOOKS.isLoaded());
  EXPECT_EQ(FAVORITE_BOOKS.count(), 0u);
  EXPECT_FALSE(fake_sd::files.count(kFile));
}

TEST_F(FavoriteBooksStoreTest, RoundTripKeepsNewestFirst) {
  addBookFile("/Books/a.epub");
  addBookFile("/Books/b.epub");
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/Books/a.epub", "Alpha", "Ann"), FavoriteBooksStore::ToggleResult::Added);
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/Books/b.epub", "Beta", "Bo"), FavoriteBooksStore::ToggleResult::Added);
  ASSERT_TRUE(fake_sd::files.count(kFile));
  EXPECT_FALSE(fake_sd::files.count(std::string(kFile) + ".tmp"));

  reload();
  const auto& books = FAVORITE_BOOKS.getBooks();
  ASSERT_EQ(books.size(), 2u);
  EXPECT_EQ(books[0].path, "/Books/b.epub");
  EXPECT_EQ(books[0].title, "Beta");
  EXPECT_EQ(books[0].author, "Bo");
  EXPECT_EQ(books[1].path, "/Books/a.epub");
  EXPECT_EQ(books[1].title, "Alpha");
  EXPECT_TRUE(books[1].coverBmpPath.empty());
  EXPECT_TRUE(FAVORITE_BOOKS.contains("/Books/a.epub"));
  EXPECT_FALSE(FAVORITE_BOOKS.contains("/Books/c.epub"));
}

TEST_F(FavoriteBooksStoreTest, ToggleRemovesAnExistingFavorite) {
  addBookFile("/a.epub");
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Added);
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Removed);
  reload();
  EXPECT_EQ(FAVORITE_BOOKS.count(), 0u);
  EXPECT_FALSE(FAVORITE_BOOKS.remove("/a.epub"));
}

TEST_F(FavoriteBooksStoreTest, CapRejectsTheFiftyFirstBook) {
  for (size_t i = 0; i < FavoriteBooksStore::MAX_FAVORITES; i++) {
    const std::string path = "/b" + std::to_string(i) + ".epub";
    addBookFile(path);
    ASSERT_EQ(FAVORITE_BOOKS.toggle(path, "T", ""), FavoriteBooksStore::ToggleResult::Added) << i;
  }
  addBookFile("/extra.epub");
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/extra.epub", "X", ""), FavoriteBooksStore::ToggleResult::Full);
  EXPECT_EQ(FAVORITE_BOOKS.count(), FavoriteBooksStore::MAX_FAVORITES);
  EXPECT_FALSE(FAVORITE_BOOKS.contains("/extra.epub"));
  // Removing one frees a slot.
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/b0.epub", "T", ""), FavoriteBooksStore::ToggleResult::Removed);
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/extra.epub", "X", ""), FavoriteBooksStore::ToggleResult::Added);
}

TEST_F(FavoriteBooksStoreTest, LoadCapsAnOversizedFile) {
  std::string json = "{\"books\":[";
  for (size_t i = 0; i < FavoriteBooksStore::MAX_FAVORITES + 10; i++) {
    const std::string path = "/b" + std::to_string(i) + ".epub";
    addBookFile(path);
    if (i) json += ",";
    json += "{\"path\":\"" + path + "\",\"title\":\"T\",\"author\":\"\"}";
  }
  json += "]}";
  fake_sd::files[kFile] = json;
  FAVORITE_BOOKS.ensureLoaded();
  EXPECT_EQ(FAVORITE_BOOKS.count(), FavoriteBooksStore::MAX_FAVORITES);
}

TEST_F(FavoriteBooksStoreTest, FailedSaveLeavesTheListUnchanged) {
  addBookFile("/a.epub");
  FAVORITE_BOOKS.ensureLoaded();
  fake_sd::failWrites = true;
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Failed);
  EXPECT_EQ(FAVORITE_BOOKS.count(), 0u);
  fake_sd::failWrites = false;
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Added);
  fake_sd::failWrites = true;
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Failed);
  EXPECT_TRUE(FAVORITE_BOOKS.contains("/a.epub"));
}

TEST_F(FavoriteBooksStoreTest, RecoversFromBackupAfterInterruptedSave) {
  addBookFile("/a.epub");
  addBookFile("/b.epub");
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Added);
  // The next save parks the old file at .bak and loses power before the temp lands.
  fake_sd::failNextReplaceAfterBackup = true;
  EXPECT_EQ(FAVORITE_BOOKS.toggle("/b.epub", "B", ""), FavoriteBooksStore::ToggleResult::Failed);
  ASSERT_FALSE(fake_sd::files.count(kFile));
  ASSERT_TRUE(fake_sd::files.count(kBackup));

  reload();
  EXPECT_TRUE(fake_sd::files.count(kFile));
  EXPECT_FALSE(fake_sd::files.count(kBackup));
  ASSERT_EQ(FAVORITE_BOOKS.count(), 1u);
  EXPECT_EQ(FAVORITE_BOOKS.getBooks()[0].path, "/a.epub");
}

TEST_F(FavoriteBooksStoreTest, PrunesBooksThatAreGone) {
  addBookFile("/a.epub");
  addBookFile("/b.epub");
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Added);
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/b.epub", "B", ""), FavoriteBooksStore::ToggleResult::Added);
  fake_sd::files.erase("/a.epub");
  reload();
  ASSERT_EQ(FAVORITE_BOOKS.count(), 1u);
  EXPECT_EQ(FAVORITE_BOOKS.getBooks()[0].path, "/b.epub");
  // The prune was persisted.
  FAVORITE_BOOKS.releaseMemory();
  fake_sd::files["/a.epub"] = "book";
  FAVORITE_BOOKS.ensureLoaded();
  EXPECT_FALSE(FAVORITE_BOOKS.contains("/a.epub"));
}

TEST_F(FavoriteBooksStoreTest, UpdatePathRepointsAndKeepsPosition) {
  addBookFile("/a.epub");
  addBookFile("/b.epub");
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Added);
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/b.epub", "B", ""), FavoriteBooksStore::ToggleResult::Added);
  // The book moves on the card first, then the store follows.
  fake_sd::files["/Shelf/a.epub"] = "book";
  fake_sd::files.erase("/a.epub");
  FAVORITE_BOOKS.updatePath("/a.epub", "/Shelf/a.epub");

  reload();
  ASSERT_EQ(FAVORITE_BOOKS.count(), 2u);
  EXPECT_EQ(FAVORITE_BOOKS.getBooks()[1].path, "/Shelf/a.epub");
  EXPECT_EQ(FAVORITE_BOOKS.getBooks()[1].title, "A");
}

TEST_F(FavoriteBooksStoreTest, UpdatePathWhileUnloadedDoesNotPruneTheMovedBook) {
  addBookFile("/a.epub");
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Added);
  FAVORITE_BOOKS.releaseMemory();

  fake_sd::files["/Read/a.epub"] = "book";
  fake_sd::files.erase("/a.epub");
  FAVORITE_BOOKS.updatePath("/a.epub", "/Read/a.epub");
  EXPECT_FALSE(FAVORITE_BOOKS.isLoaded());

  FAVORITE_BOOKS.ensureLoaded();
  ASSERT_EQ(FAVORITE_BOOKS.count(), 1u);
  EXPECT_EQ(FAVORITE_BOOKS.getBooks()[0].path, "/Read/a.epub");
}

TEST_F(FavoriteBooksStoreTest, UpdatePathIgnoresUnknownBooks) {
  addBookFile("/a.epub");
  ASSERT_EQ(FAVORITE_BOOKS.toggle("/a.epub", "A", ""), FavoriteBooksStore::ToggleResult::Added);
  const std::string before = fake_sd::files[kFile];
  FAVORITE_BOOKS.updatePath("/other.epub", "/x/other.epub");
  EXPECT_EQ(fake_sd::files[kFile], before);
}

TEST_F(FavoriteBooksStoreTest, SkipsEntriesWithoutPathAndToleratesMissingArray) {
  addBookFile("/a.epub");
  fake_sd::files[kFile] = R"({"books":[{"title":"no path"},{"path":"/a.epub","title":"A"}]})";
  FAVORITE_BOOKS.ensureLoaded();
  ASSERT_EQ(FAVORITE_BOOKS.count(), 1u);
  EXPECT_EQ(FAVORITE_BOOKS.getBooks()[0].path, "/a.epub");

  fake_sd::files[kFile] = "{}";
  reload();
  EXPECT_EQ(FAVORITE_BOOKS.count(), 0u);
}
