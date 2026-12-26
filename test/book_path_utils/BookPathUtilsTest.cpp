#include <gtest/gtest.h>

#include "src/util/BookPathUtils.h"

using book_path::baseName;
using book_path::isPathInside;
using book_path::isSameFolder;
using book_path::isSystemFolderName;
using book_path::joinPath;
using book_path::moveDestination;
using book_path::normalizeDirectory;
using book_path::parentPath;

TEST(BookPathUtils, BaseName) {
  EXPECT_EQ(baseName("/Books/a.epub"), "a.epub");
  EXPECT_EQ(baseName("/a.epub"), "a.epub");
  EXPECT_EQ(baseName("a.epub"), "a.epub");
  EXPECT_EQ(baseName("/Books/Sci-Fi/"), "Sci-Fi");
  EXPECT_EQ(baseName("/"), "");
}

TEST(BookPathUtils, JoinPathHandlesRootAndSlashes) {
  EXPECT_EQ(joinPath("/", "a.epub"), "/a.epub");
  EXPECT_EQ(joinPath("", "a.epub"), "/a.epub");
  EXPECT_EQ(joinPath("/Books", "a.epub"), "/Books/a.epub");
  EXPECT_EQ(joinPath("/Books/", "a.epub"), "/Books/a.epub");
  EXPECT_EQ(joinPath("/Books", "/a.epub"), "/Books/a.epub");
}

TEST(BookPathUtils, ParentPath) {
  EXPECT_EQ(parentPath("/a.epub"), "/");
  EXPECT_EQ(parentPath("/Books/a.epub"), "/Books");
  EXPECT_EQ(parentPath("/Books/Sci-Fi"), "/Books");
  EXPECT_EQ(parentPath("/Books/Sci-Fi/"), "/Books");
  EXPECT_EQ(parentPath("/"), "/");
  EXPECT_EQ(parentPath("a.epub"), "/");
}

TEST(BookPathUtils, NormalizeDirectory) {
  EXPECT_EQ(normalizeDirectory(""), "/");
  EXPECT_EQ(normalizeDirectory("/"), "/");
  EXPECT_EQ(normalizeDirectory("/Books/"), "/Books");
  EXPECT_EQ(normalizeDirectory("/Books//"), "/Books");
}

TEST(BookPathUtils, MoveDestinationKeepsTheFileName) {
  EXPECT_EQ(moveDestination("/a.epub", "/Books"), "/Books/a.epub");
  EXPECT_EQ(moveDestination("/Books/a.epub", "/"), "/a.epub");
  EXPECT_EQ(moveDestination("/Books/a.epub", "/Books/Sci-Fi/"), "/Books/Sci-Fi/a.epub");
  EXPECT_EQ(moveDestination("/Books/My Book (2).epub", "/Read"), "/Read/My Book (2).epub");
}

TEST(BookPathUtils, SameFolderIsANoOp) {
  EXPECT_TRUE(isSameFolder("/a.epub", "/"));
  EXPECT_TRUE(isSameFolder("/Books/a.epub", "/Books"));
  EXPECT_TRUE(isSameFolder("/Books/a.epub", "/Books/"));
  EXPECT_FALSE(isSameFolder("/Books/a.epub", "/"));
  EXPECT_FALSE(isSameFolder("/Books/a.epub", "/Books/Sci-Fi"));
  EXPECT_FALSE(isSameFolder("/Books/a.epub", "/Book"));
}

TEST(BookPathUtils, PathInsideRespectsComponentBoundaries) {
  EXPECT_TRUE(isPathInside("/Books", "/Books"));
  EXPECT_TRUE(isPathInside("/Books/Sci-Fi", "/Books"));
  EXPECT_TRUE(isPathInside("/Books/Sci-Fi/", "/Books/"));
  EXPECT_TRUE(isPathInside("/Anything", "/"));
  EXPECT_FALSE(isPathInside("/Books2", "/Books"));
  EXPECT_FALSE(isPathInside("/Book", "/Books"));
  EXPECT_FALSE(isPathInside("/Read", "/Books"));
}

TEST(BookPathUtils, SystemFoldersAreHiddenCaseInsensitively) {
  EXPECT_TRUE(isSystemFolderName(".crosspoint"));
  EXPECT_TRUE(isSystemFolderName(".CrossPoint"));
  EXPECT_TRUE(isSystemFolderName(".crossink"));
  EXPECT_TRUE(isSystemFolderName("System Volume Information"));
  EXPECT_FALSE(isSystemFolderName("Books"));
  EXPECT_FALSE(isSystemFolderName(".sleep"));
  EXPECT_FALSE(isSystemFolderName(".crosspoint2"));
}
