#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

#include "../src/ck-browser/bookmark_manager.h"

static void test_html_escape_roundtrip()
{
    assert(escape_html("plain text") == "plain text");
    assert(escape_html("A & B < C > \"D\"") == "A &amp; B &lt; C &gt; &quot;D&quot;");

    assert(unescape_html("plain text") == "plain text");
    assert(unescape_html("A &amp; B &lt; C &gt; &quot;D&quot;") == "A & B < C > \"D\"");
    assert(unescape_html("O&#39;Reilly &apos;Books&#x27; &#X27;X&apos;") == "O'Reilly 'Books' 'X'");
    /* General decimal and hex numeric character references (third-party browser exports) */
    assert(unescape_html("&#34;quoted&#34; &amp; &#38; &#60;tag&#62;") == "\"quoted\" & & <tag>");
    assert(unescape_html("It&#8217;s &#x2019; &#x1F600;") == "It\xE2\x80\x99s \xE2\x80\x99 \xF0\x9F\x98\x80");
    /* Invalid, NUL, surrogate, and out-of-range numeric entities remain unchanged */
    assert(unescape_html("&#0; &#xD800; &#x110000; &#; &#x; &#12x;") ==
           "&#0; &#xD800; &#x110000; &#; &#x; &#12x;");
    /* Must not double-unescape */
    assert(unescape_html("&amp;lt;script&amp;gt;") == "&lt;script&gt;");
    /* Unknown or unterminated entities pass through unchanged */
    assert(unescape_html("a &unknown; b & c") == "a &unknown; b & c");
    assert(unescape_html("a &amp") == "a &amp");

    const std::string tricky = "https://example.org/search?a=1&b=2&title=<\"test\">";
    assert(unescape_html(escape_html(tricky)) == tricky);
}

static void test_netscape_roundtrip_and_nesting()
{
    auto root = std::make_unique<BookmarkGroup>();
    root->name = "Bookmarks Menu";

    /* Root-level entry */
    {
        auto e = std::make_unique<BookmarkEntry>();
        e->name = "Root & <Home>";
        e->url = "https://example.org/?a=1&b=2";
        e->show_in_menu = true;
        e->icon_png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0xFF, 0x42};
        root->entries.push_back(std::move(e));
    }

    /* Nested folders (3 levels deep) */
    BookmarkGroup *work = add_bookmark_group(root.get(), "Work & \"Projects\"");
    BookmarkGroup *specs = add_bookmark_group(work, "Specs <v2>");
    BookmarkGroup *deep = add_bookmark_group(specs, "Deep");
    BookmarkGroup *empty_folder = add_bookmark_group(root.get(), "Empty Folder");
    (void)empty_folder;

    {
        auto e = std::make_unique<BookmarkEntry>();
        e->name = "Tracker";
        e->url = "https://bugs.example.org/list?status=open&prio=1";
        e->show_in_menu = false;
        work->entries.push_back(std::move(e));
    }
    {
        auto e = std::make_unique<BookmarkEntry>();
        e->name = "RFC 3986";
        e->url = "https://www.rfc-editor.org/rfc/rfc3986";
        e->show_in_menu = true;
        deep->entries.push_back(std::move(e));
    }

    std::string html = serialize_netscape_bookmarks(root.get());
    assert(html.find("<!DOCTYPE NETSCAPE-Bookmark-file-1>") != std::string::npos);
    assert(html.find("Work &amp; &quot;Projects&quot;") != std::string::npos);
    assert(html.find("Specs &lt;v2&gt;") != std::string::npos);
    assert(html.find("https://example.org/?a=1&amp;b=2") != std::string::npos);
    assert(html.find("ICON=\"data:image/png;base64,") != std::string::npos);

    auto parsed = std::make_unique<BookmarkGroup>();
    parsed->name = "Bookmarks Menu";
    parse_netscape_bookmarks(html, parsed.get());

    assert(parsed->entries.size() == 1);
    assert(parsed->entries[0]->name == "Root & <Home>");
    assert(parsed->entries[0]->url == "https://example.org/?a=1&b=2");
    assert(parsed->entries[0]->show_in_menu == true);
    assert(parsed->entries[0]->icon_png == std::vector<unsigned char>({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0xFF, 0x42}));

    assert(parsed->children.size() == 2);
    assert(parsed->children[0]->name == "Work & \"Projects\"");
    assert(parsed->children[1]->name == "Empty Folder");
    assert(parsed->children[1]->entries.empty());
    assert(parsed->children[1]->children.empty());

    BookmarkGroup *p_work = parsed->children[0].get();
    assert(p_work->entries.size() == 1);
    assert(p_work->entries[0]->name == "Tracker");
    assert(p_work->entries[0]->url == "https://bugs.example.org/list?status=open&prio=1");
    assert(p_work->entries[0]->show_in_menu == false);

    assert(p_work->children.size() == 1);
    BookmarkGroup *p_specs = p_work->children[0].get();
    assert(p_specs->name == "Specs <v2>");
    assert(p_specs->children.size() == 1);
    BookmarkGroup *p_deep = p_specs->children[0].get();
    assert(p_deep->name == "Deep");
    assert(p_deep->entries.size() == 1);
    assert(p_deep->entries[0]->name == "RFC 3986");
    assert(p_deep->entries[0]->url == "https://www.rfc-editor.org/rfc/rfc3986");
    assert(p_deep->entries[0]->show_in_menu == true);

    /* Second roundtrip must not double-escape */
    std::string html2 = serialize_netscape_bookmarks(parsed.get());
    auto parsed2 = std::make_unique<BookmarkGroup>();
    parsed2->name = "Bookmarks Menu";
    parse_netscape_bookmarks(html2, parsed2.get());
    assert(parsed2->entries.size() == 1);
    assert(parsed2->entries[0]->name == "Root & <Home>");
    assert(parsed2->entries[0]->url == "https://example.org/?a=1&b=2");
    assert(parsed2->children[0]->name == "Work & \"Projects\"");
}

static void test_lowercase_and_malformed_html()
{
    const std::string lowercase_html =
        "<dl><p>\n"
        "  <dt><h3>  News &amp; Media  </h3>\n"
        "  <dl><p>\n"
        "    <dt><a href='https://news.example.org/?x=1&amp;y=2' show_in_menu='true'>Daily &quot;News&quot;</a>\n"
        "    <dt><a href=\"\">Ignored Empty Href</a>\n"
        "    <dt><a href=\"https://broken.example\">Unclosed link\n"
        "  </dl><p>\n"
        "</dl><p>\n";

    auto root = std::make_unique<BookmarkGroup>();
    root->name = "Bookmarks Menu";
    parse_netscape_bookmarks(lowercase_html, root.get());
    assert(root->children.size() == 1);
    assert(root->children[0]->name == "News & Media");
    assert(root->children[0]->entries.size() == 1);
    assert(root->children[0]->entries[0]->name == "Daily \"News\"");
    assert(root->children[0]->entries[0]->url == "https://news.example.org/?x=1&y=2");
    assert(root->children[0]->entries[0]->show_in_menu == true);

    /* Empty and garbage inputs do not crash */
    auto empty_root = std::make_unique<BookmarkGroup>();
    parse_netscape_bookmarks("", empty_root.get());
    parse_netscape_bookmarks("<<<>>></DL></DL><A HREF=\"unclosed", empty_root.get());
    assert(empty_root->entries.empty());
    assert(empty_root->children.empty());
}

static void test_tree_mutations_and_queries()
{
    std::unique_ptr<BookmarkGroup> root = create_default_bookmark_tree();
    assert(root != nullptr);
    assert(root->children.size() == 2);
    BookmarkGroup *favorites = root->children[0].get();
    BookmarkGroup *other = root->children[1].get();
    BookmarkGroup *work = favorites->children[0].get();

    assert(find_parent_group(root.get(), favorites) == root.get());
    assert(find_parent_group(root.get(), work) == favorites);
    assert(is_group_descendant_or_same(work, favorites));
    assert(is_group_descendant_or_same(favorites, favorites));
    assert(!is_group_descendant_or_same(other, favorites));

    auto e1 = std::make_unique<BookmarkEntry>();
    e1->name = "One";
    e1->url = "https://one.example";
    e1->show_in_menu = true;
    BookmarkEntry *e1_ptr = e1.get();
    work->entries.push_back(std::move(e1));

    auto e2 = std::make_unique<BookmarkEntry>();
    e2->name = "Two";
    e2->url = "https://two.example";
    e2->show_in_menu = false;
    favorites->entries.push_back(std::move(e2));

    BookmarkGroup *found_group = nullptr;
    assert(find_bookmark_by_url(root.get(), "https://one.example", &found_group) == e1_ptr);
    assert(found_group == work);
    assert(find_bookmark_parent_group(root.get(), e1_ptr) == work);

    std::vector<BookmarkEntry *> menu_entries;
    collect_bookmark_menu_entries(root.get(), menu_entries);
    assert(menu_entries.size() == 1);
    assert(menu_entries[0] == e1_ptr);

    /* Move subtree entries and remove folder */
    move_all_bookmarks_from_subtree(favorites, other);
    assert(favorites->entries.empty());
    assert(work->entries.empty());
    assert(other->entries.size() == 2);

    std::unique_ptr<BookmarkEntry> detached = detach_bookmark_entry_from_group(other, e1_ptr);
    assert(detached != nullptr);
    assert(detached->url == "https://one.example");
    assert(other->entries.size() == 1);

    remove_bookmark_group_from_parent(root.get(), favorites);
    assert(root->children.size() == 1);
    assert(root->children[0].get() == other);
}

static void test_file_save_load_roundtrip()
{
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !base_tmp[0]) base_tmp = "/tmp";
    std::string xdg_root = std::string(base_tmp) + "/ck-browser-bm-test-" + std::to_string((long long)getpid());
    std::string nested_xdg = xdg_root + "/nested/config";
    assert(setenv("XDG_CONFIG_HOME", nested_xdg.c_str(), 1) == 0);

    auto root = std::make_unique<BookmarkGroup>();
    root->name = "Bookmarks Menu";
    BookmarkGroup *folder = add_bookmark_group(root.get(), "Saved & \"Verified\"");
    auto entry = std::make_unique<BookmarkEntry>();
    entry->name = "Disk Roundtrip";
    entry->url = "https://disk.example.org/?k=1&v=2";
    entry->show_in_menu = true;
    folder->entries.push_back(std::move(entry));

    replace_bookmark_root(std::move(root));
    save_bookmarks_to_file();

    const char *saved_path = get_bookmarks_file_path();
    assert(saved_path != nullptr);
    assert(std::string(saved_path) == nested_xdg + "/ck-core/bookmarks.html");

    std::unique_ptr<BookmarkGroup> reloaded = load_bookmarks_from_file();
    assert(reloaded != nullptr);
    assert(reloaded->children.size() == 1);
    assert(reloaded->children[0]->name == "Saved & \"Verified\"");
    assert(reloaded->children[0]->entries.size() == 1);
    assert(reloaded->children[0]->entries[0]->name == "Disk Roundtrip");
    assert(reloaded->children[0]->entries[0]->url == "https://disk.example.org/?k=1&v=2");
    assert(reloaded->children[0]->entries[0]->show_in_menu == true);

    /* Clean up temporary directory tree */
    unlink(saved_path);
    rmdir((nested_xdg + "/ck-core").c_str());
    rmdir(nested_xdg.c_str());
    rmdir((xdg_root + "/nested").c_str());
    rmdir(xdg_root.c_str());
    replace_bookmark_root(nullptr);
}

static void test_reorder_bookmarks_and_roundtrip()
{
    auto root = std::make_unique<BookmarkGroup>();
    root->name = "Bookmarks";

    auto add_entry = [&](const char *name, const char *url) -> BookmarkEntry * {
        auto e = std::make_unique<BookmarkEntry>();
        e->name = name;
        e->url = url;
        BookmarkEntry *ptr = e.get();
        root->entries.push_back(std::move(e));
        return ptr;
    };

    BookmarkEntry *a = add_entry("Alpha", "https://alpha.example/");
    BookmarkEntry *b = add_entry("Beta", "https://beta.example/");
    BookmarkEntry *c = add_entry("Gamma", "https://gamma.example/");

    /* Boundary checks */
    assert(!move_bookmark_entry_up(root.get(), a));
    assert(!move_bookmark_entry_down(root.get(), c));
    assert(!move_bookmark_entry_up(nullptr, b));
    assert(!move_bookmark_entry_down(root.get(), nullptr));

    /* Move Beta up -> [Beta, Alpha, Gamma] */
    assert(move_bookmark_entry_up(root.get(), b));
    assert(root->entries[0].get() == b);
    assert(root->entries[1].get() == a);
    assert(root->entries[2].get() == c);

    /* Move Alpha down -> [Beta, Gamma, Alpha] */
    assert(move_bookmark_entry_down(root.get(), a));
    assert(root->entries[0].get() == b);
    assert(root->entries[1].get() == c);
    assert(root->entries[2].get() == a);

    /* Order persists through Netscape HTML serialize + parse roundtrip */
    std::string html = serialize_netscape_bookmarks(root.get());
    auto parsed = std::make_unique<BookmarkGroup>();
    parsed->name = "Bookmarks";
    parse_netscape_bookmarks(html, parsed.get());
    assert(parsed->entries.size() == 3);
    assert(parsed->entries[0]->name == "Beta");
    assert(parsed->entries[1]->name == "Gamma");
    assert(parsed->entries[2]->name == "Alpha");
}

int main()
{
    test_html_escape_roundtrip();
    test_netscape_roundtrip_and_nesting();
    test_lowercase_and_malformed_html();
    test_tree_mutations_and_queries();
    test_reorder_bookmarks_and_roundtrip();
    test_file_save_load_roundtrip();
    printf("ck_browser_bookmark_test: all checks passed\n");
    return 0;
}
