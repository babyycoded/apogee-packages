// Files (Nautilus) for people coming from Windows. Tabs and window buttons at the top, the address bar below, then a command bar,
// folders on the left. Nautilus itself isn't changed: the extension lives inside it and rearranges existing parts of the window, using Nautilus' own actions (view.cut, view.sort…).
// The interface turns it on: its gtk4.css contains the word "apogee-files: explorer". Without the word, or if a part of the window isn't found, the window stays as it was.
#include <adwaita.h>
#include <glib/gi18n-lib.h>
#include <nautilus-extension.h>

typedef struct {
    GtkWidget   *win;
    GtkWidget   *overview, *split, *toolbar, *tabs, *find;                 // parts of Nautilus itself
    AdwToolbarView *side, *content;
    AdwHeaderBar   *head;
    GtkWidget   *outer, *up, *again;                                       // ours
    GtkWidget   *room;                                                     // keeps the tabs at the left edge, so that the plus stands right after the last one
    AdwTabView  *view;
    GListModel  *path;                                                     // buttons of the address bar
    GtkWidget   *entry; int chars;                                         // width of the address bar
    GtkEventController *keys;
    GtkWidget   *dots; int least[2];                                       // "⋮" in the address bar: the same things are under "…"; GNOME's minimum window size
    GtkWidget   *foot, *ask;                                               // GNOME's bottom bar in a narrow window; the word "Search"
    GtkWidget   *words[3], *bar;                                           // labels hidden in a narrow window
    GMenu       *create;
    int          full;                                                     // width of the command bar with labels
    GtkWidget   *total, *picked; GListModel *files; guint soon; gsize mark, held; char *size; gint64 till;            // the status bar at the bottom: how many items in total and how many are selected
} Dress;

static GHashTable     *dressed;                                            // window → Dress
static gboolean        on;

static GtkWidget *find(GtkWidget *w, const char *type) {
    if (!w) return NULL;
    if (g_strcmp0(G_OBJECT_TYPE_NAME(w), type) == 0) return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) { GtkWidget *r = find(c, type); if (r) return r; }
    return NULL;
}
static GtkWidget *find_action(GtkWidget *w, const char *action) {
    if (GTK_IS_ACTIONABLE(w) && g_strcmp0(gtk_actionable_get_action_name(GTK_ACTIONABLE(w)), action) == 0) return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) { GtkWidget *r = find_action(c, action); if (r) return r; }
    return NULL;
}

// ---------- buttons and lists ----------
static GtkWidget *icon(const char *name) { GtkWidget *i = gtk_image_new_from_icon_name(name); gtk_image_set_pixel_size(GTK_IMAGE(i), 18); return i; }
static GtkWidget *act(const char *name, const char *tip, const char *action) {
    GtkWidget *b = gtk_button_new(); gtk_button_set_child(GTK_BUTTON(b), icon(name));
    gtk_widget_set_tooltip_text(b, tip); gtk_widget_set_focus_on_click(b, FALSE); gtk_widget_add_css_class(b, "flat");
    gtk_accessible_update_property(GTK_ACCESSIBLE(b), GTK_ACCESSIBLE_PROPERTY_LABEL, tip, -1);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
    return b;
}
static GtkWidget *drop(const char *name, const char *word, GMenuModel *model, GtkWidget **label) {
    GtkWidget *b = gtk_menu_button_new(), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), icon(name));
    if (label) { *label = gtk_label_new(word); gtk_box_append(GTK_BOX(row), *label); GtkWidget *a = icon("apogee-down-symbolic"); gtk_image_set_pixel_size(GTK_IMAGE(a), 12); gtk_widget_add_css_class(a, "dim-label"); gtk_box_append(GTK_BOX(row), a); }
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER); gtk_menu_button_set_child(GTK_MENU_BUTTON(b), row); gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(b), model);
    gtk_widget_set_tooltip_text(b, word); gtk_widget_set_focus_on_click(b, FALSE); gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(b), FALSE);
    GtkPopover *p = gtk_menu_button_get_popover(GTK_MENU_BUTTON(b));
    if (p) { gtk_popover_set_has_arrow(p, FALSE); gtk_widget_set_halign(GTK_WIDGET(p), GTK_ALIGN_START); }
    g_object_unref(model);
    return b;
}
static void item(GMenu *m, const char *word, const char *action, const char *accel) {      // accel "": no row while the command makes no sense
    GMenuItem *i = g_menu_item_new(word, action); g_menu_item_set_attribute(i, "hidden-when", "s", accel && !*accel ? "action-disabled" : "action-missing");
    if (accel && *accel) g_menu_item_set_attribute(i, "accel", "s", accel);
    g_menu_append_item(m, i); g_object_unref(i);
}
static GMenu *section(GMenu *into) { GMenu *s = g_menu_new(); g_menu_append_section(into, NULL, G_MENU_MODEL(s)); g_object_unref(s); return s; }

static GMenuModel *sort_menu(void) {
    GMenu *m = g_menu_new(), *s = section(m);
    item(s, _("Name, A to Z"), "view.sort(('name',false))", NULL); item(s, _("Name, Z to A"), "view.sort(('name',true))", NULL); s = section(m);
    item(s, _("Newest first"), "view.sort(('date_modified',true))", NULL); item(s, _("Oldest first"), "view.sort(('date_modified',false))", NULL); s = section(m);
    item(s, _("Largest first"), "view.sort(('size',true))", NULL); item(s, _("Smallest first"), "view.sort(('size',false))", NULL); s = section(m);
    item(s, _("Type"), "view.sort(('type',false))", NULL);
    return G_MENU_MODEL(m);
}
static GMenuModel *view_menu(void) {
    GMenu *m = g_menu_new(), *s = section(m);
    item(s, _("Icons"), "slot.files-view-mode(uint32 2)", "<Control>2"); item(s, _("Details"), "slot.files-view-mode(uint32 1)", "<Control>1"); s = section(m);
    item(s, _("Larger"), "view.zoom-in", "<Control>plus"); item(s, _("Smaller"), "view.zoom-out", "<Control>minus"); item(s, _("Default size"), "view.zoom-standard", "<Control>0"); s = section(m);
    item(s, _("Columns…"), "view.visible-columns", ""); item(s, _("Icon captions…"), "view.visible-captions", ""); s = section(m);
    item(s, _("Hidden files"), "view.show-hidden-files", "<Control>h"); item(s, _("Sidebar"), "win.toggle-sidebar", "");
    return G_MENU_MODEL(m);
}
static GMenuModel *more_menu(void) {
    GMenu *m = g_menu_new(), *s = section(m);
    item(s, _("Undo"), "win.undo", "<Control>z"); item(s, _("Redo"), "win.redo", "<Control><Shift>z"); s = section(m);
    item(s, _("Select all"), "view.select-all", "<Control>a"); item(s, _("Invert selection"), "view.invert-selection", "<Control><Shift>i"); item(s, _("Select by pattern…"), "view.select-pattern", "<Control>s"); s = section(m);
    item(s, _("Pin folder to sidebar"), "slot.bookmark-current-directory", "<Control>d"); item(s, _("Open folder in terminal"), "view.current-directory-console", ""); s = section(m);
    item(s, _("New window"), "app.clone-window", "<Control>n"); s = section(m);
    item(s, _("Files settings"), "app.preferences", "<Control>comma"); item(s, _("Keyboard shortcuts"), "app.shortcuts", "<Control>question");
    return G_MENU_MODEL(m);
}

// "New": a folder and everything in Templates. Each tab has its own list of templates, kept by Nautilus itself.
static void fill_create(GtkMenuButton *b, gpointer data) {
    Dress *d = data; GObject *slot = NULL; GMenuModel *made = NULL;
    g_menu_remove_all(d->create);
    GMenu *s = section(d->create); item(s, _("Folder"), "view.new-folder", "<Control><Shift>n");
    g_object_get(d->win, "active-slot", &slot, NULL);
    if (slot && g_object_class_find_property(G_OBJECT_GET_CLASS(slot), "templates-menu")) g_object_get(slot, "templates-menu", &made, NULL);
    if (made) { g_menu_append_section(d->create, NULL, made); g_object_unref(made); }
    g_clear_object(&slot);
}
static GtkWidget *rule(void) { GtkWidget *r = gtk_separator_new(GTK_ORIENTATION_VERTICAL); gtk_widget_add_css_class(r, "apogee-rule"); return r; }

// In a narrow window New, Sort and View keep only their icons; whatever still doesn't fit is scrolled with the wheel.
static void fit(GtkAdjustment *a, gpointer data) {
    Dress *d = data; const gboolean wide = gtk_adjustment_get_page_size(a) >= d->full;
    if (d->full > 0) for (int i = 0; i < 3; i++) gtk_widget_set_visible(d->words[i], wide);
}
#define put(x) gtk_box_append(GTK_BOX(b), x)
static GtkWidget *commands(Dress *d) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2), *w; gtk_widget_add_css_class(b, "apogee-commands");
    d->create = g_menu_new();
    put(w = drop("apogee-plus-symbolic", _("New"), G_MENU_MODEL(g_object_ref(d->create)), &d->words[0]));
    gtk_menu_button_set_create_popup_func(GTK_MENU_BUTTON(w), fill_create, d, NULL);
    put(rule());
    put(act("apogee-cut-symbolic", _("Cut (Ctrl+X)"), "view.cut")); put(act("apogee-copy-symbolic", _("Copy (Ctrl+C)"), "view.copy")); put(act("apogee-paste-symbolic", _("Paste (Ctrl+V)"), "view.paste"));
    put(act("apogee-rename-symbolic", _("Rename (F2)"), "view.rename")); put(act("apogee-trash-symbolic", _("Move to trash (Delete)"), "view.move-to-trash"));
    put(rule());
    put(drop("apogee-sort-symbolic", _("Sort"), sort_menu(), &d->words[1])); put(drop("apogee-view-symbolic", C_("toolbar", "View"), view_menu(), &d->words[2])); put(drop("apogee-more-symbolic", _("More"), more_menu(), NULL));
    w = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); gtk_widget_set_hexpand(w, TRUE); put(w);
    put(act("apogee-props-symbolic", _("Properties (Alt+Enter)"), "apogee.properties"));
    GtkWidget *roll = gtk_scrolled_window_new(); gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(roll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(roll), b); gtk_widget_add_css_class(roll, "apogee-commands-row");
    g_signal_connect(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(roll)), "changed", G_CALLBACK(fit), d);
    d->bar = b;
    return roll;
}
#undef put

// ---------- the context menu ----------
// Order, words and icons are the same as in the desktop menu. The source is Nautilus' own menu: what isn't there isn't here either, and what we don't know goes under More.
// An icon is found by its label: the table has English words, the translation is compared. Letter case doesn't matter: Nautilus has “Open in New Tab”, we have “Open in new tab”.
static const char *const PICS[][2] = {
    {N_("Open"), "open"}, {N_("Open in new tab"), "plus"}, {N_("Open in new window"), "window"}, {N_("Open with…"), "apps"}, {N_("Open with"), "apps"}, {N_("Open in terminal"), "terminal"}, {N_("Open folder in terminal"), "terminal"}, {N_("Show in folder"), "folderopen"}, {N_("Extract"), "archive"}, {N_("Run"), "run"}, {N_("Start"), "run"},
    {N_("Cut"), "cut"}, {N_("Copy"), "copy"}, {N_("Paste"), "paste"}, {N_("Paste into folder"), "paste"}, {N_("Rename"), "rename"}, {N_("Rename…"), "rename"}, {N_("Delete"), "trash"}, {N_("Delete permanently…"), "close"}, {N_("Restore"), "undo"}, {N_("Empty trash…"), "trash"}, {N_("Compress…"), "archive"},
    {N_("Properties"), "props"}, {N_("More"), "more"}, {N_("View"), "tiles"}, {N_("Sort by"), "arrange"}, {N_("New"), "plus"}, {N_("Folder"), "newfolder"}, {N_("Undo"), "undo"}, {N_("Reload"), "update"}, {N_("Pin to sidebar"), "pin"}, {N_("Unpin"), "unpin"}, {N_("Pin folder to sidebar"), "pin"}, {N_("New window"), "window"}, {N_("Files settings"), "settings"}, {N_("Keyboard shortcuts"), "keyboard"}, {N_("Eject"), "leaving"},
};
static const char *const SAY[][2] = {{"Remove from _Bookmarks", N_("Unpin")}, {"Add to _Bookmarks", N_("Pin to sidebar")}};      // left: a string from Nautilus' own translation; right: the same in the words people expect
static gboolean alike(const char *shown, const char *word) { char *a = g_utf8_casefold(shown ? shown : "", -1), *b = g_utf8_casefold(word, -1); const gboolean yes = !strcmp(a, b); g_free(a); g_free(b); return yes; }
static gboolean theirs(const char *shown, const char *id) { char **p = g_strsplit(g_dgettext("nautilus", id), "_", -1), *word = g_strjoinv("", p); const gboolean yes = alike(shown, word); g_strfreev(p); g_free(word); return yes; }      // without the underscore of the mnemonic
typedef struct { GPtrArray *known, *rest; } Haul;                          // commands without targets; everything else as is
static char *text_of(GMenuItem *i, const char *key) { char *v = NULL; g_menu_item_get_attribute(i, key, "s", &v); return v; }
static void haul(GMenuModel *m, Haul *h) {
    for (int n = 0; n < g_menu_model_get_n_items(m); n++) {
        GMenuItem *i = g_menu_item_new_from_model(m, n); GMenuModel *in = g_menu_model_get_item_link(m, n, G_MENU_LINK_SECTION), *sub = g_menu_model_get_item_link(m, n, G_MENU_LINK_SUBMENU);
        char *kind = text_of(i, "nautilus-menu-item"), *action = text_of(i, "action"); GVariant *what = g_menu_item_get_attribute_value(i, "target", NULL);
        if (in) haul(in, h); else if (sub && !g_strcmp0(kind, "open_in_view_submenu")) haul(sub, h);
        else if (!g_strcmp0(kind, "templates-submenu")) ; else g_ptr_array_add(sub || what || !action ? h->rest : h->known, g_object_ref(i));
        g_free(kind); g_free(action); g_clear_pointer(&what, g_variant_unref); g_clear_object(&in); g_clear_object(&sub); g_object_unref(i);
    }
}
static gboolean has(Haul *h, const char *action) { for (guint n = 0; n < h->known->len; n++) { char *a = text_of(h->known->pdata[n], "action"); const gboolean same = !g_strcmp0(a, action); g_free(a); if (same) return TRUE; } return FALSE; }
static void move(GMenu *s, Haul *h, const char *action, const char *word, const char *accel, const char *mine) {      // mine: our command instead of Nautilus'
    gboolean done = FALSE;
    for (guint n = 0; n < h->known->len; ) {
        GMenuItem *i = h->known->pdata[n]; char *a = text_of(i, "action"); const gboolean same = !g_strcmp0(a, action); g_free(a); if (!same) { n++; continue; }
        if (!done) { g_menu_item_set_label(i, word); if (accel) g_menu_item_set_attribute(i, "accel", "s", accel); if (mine) { g_menu_item_set_action_and_target_value(i, mine, NULL); g_menu_item_set_attribute(i, "hidden-when", NULL); } g_menu_append_item(s, i); done = TRUE; }
        g_ptr_array_remove_index(h->known, n);
    }
}
static void branch(GMenu *s, const char *word, GMenuModel *m) { g_menu_append_submenu(s, word, m); g_object_unref(m); }
static void leftovers(GMenu *m, Haul *h) {                                 // unknown items: extensions go right into the menu, the rest under More
    GMenu *s = section(m), *deep = g_menu_new();
    for (guint n = 0; n < h->rest->len; n++) g_menu_append_item(s, h->rest->pdata[n]);
    for (guint n = 0; n < h->known->len; n++) { GMenuItem *i = h->known->pdata[n]; char *a = text_of(i, "action"); g_menu_append_item(g_str_has_prefix(a, "extensions.") ? s : deep, i); g_free(a); }
    if (g_menu_model_get_n_items(G_MENU_MODEL(deep))) branch(section(m), _("More"), G_MENU_MODEL(g_object_ref(deep)));
    g_object_unref(deep);
}
static GMenuModel *for_files(Haul *h) {
    GMenu *m = g_menu_new(), *s = section(m);
    move(s, h, "view.open-with-default-application", _("Open"), "Return", NULL); move(s, h, "view.open-item-new-tab", _("Open in new tab"), NULL, NULL); move(s, h, "view.open-item-new-window", _("Open in new window"), NULL, NULL);
    move(s, h, "view.open-with-other-application", _("Open with…"), NULL, NULL); move(s, h, "view.console", _("Open in terminal"), NULL, NULL); move(s, h, "view.open-item-location", _("Show in folder"), NULL, NULL); move(s, h, "view.run-in-terminal", _("Run"), NULL, NULL);
    s = section(m); move(s, h, "view.cut", _("Cut"), "<Control>x", NULL); move(s, h, "view.copy", _("Copy"), "<Control>c", NULL); move(s, h, "view.paste-into", _("Paste into folder"), NULL, NULL);
    if (has(h, "view.properties")) { GMenuItem *i = g_menu_item_new(_("Copy path"), "apogee.copy-path"); g_menu_item_set_attribute(i, "accel", "s", "<Control><Shift>c"); g_menu_append_item(s, i); g_object_unref(i); }
    s = section(m); move(s, h, "view.rename", _("Rename"), "F2", NULL); move(s, h, "view.move-to-trash", _("Delete"), "Delete", NULL); move(s, h, "view.restore-from-trash", _("Restore"), NULL, NULL);
    move(s, h, "view.delete-from-trash", _("Delete permanently…"), NULL, NULL); move(s, h, "view.delete-permanently-menu-item", _("Delete permanently…"), NULL, NULL); move(s, h, "view.permanent-delete-permanently-menu-item", _("Delete permanently…"), NULL, NULL);
    s = section(m); move(s, h, "view.compress", _("Compress…"), NULL, NULL); move(s, h, "view.extract-here", _("Extract"), NULL, NULL); move(s, h, "view.extract-to", _("Extract to…"), NULL, NULL);
    GMenu *last = g_menu_new(); move(last, h, "view.properties", _("Properties"), "<Alt>Return", "apogee.properties");
    leftovers(m, h); g_menu_append_section(m, NULL, G_MENU_MODEL(last)); g_object_unref(last);
    return G_MENU_MODEL(m);
}
static GMenuModel *for_folder(Haul *h, Dress *d) {
    GMenu *m = g_menu_new(), *s = section(m);
    branch(s, _("View"), view_menu()); branch(s, _("Sort by"), sort_menu());
    s = section(m); move(s, h, "view.paste", _("Paste"), "<Control>v", NULL); move(s, h, "view.create-link", _("Paste as link"), NULL, NULL); item(s, _("Undo"), "win.undo", "<Control>z");
    if (has(h, "view.new-folder")) { fill_create(NULL, d); GMenu *no = g_menu_new(); move(no, h, "view.new-folder", "", NULL, NULL); g_object_unref(no); branch(s, _("New"), G_MENU_MODEL(g_object_ref(d->create))); }
    s = section(m); move(s, h, "view.select-all", _("Select all"), "<Control>a", NULL); move(s, h, "view.current-directory-console", _("Open in terminal"), NULL, NULL); move(s, h, "view.empty-trash", _("Empty trash…"), NULL, NULL);
    GMenu *last = g_menu_new(); move(last, h, "view.current-directory-properties", _("Properties"), "<Alt>Return", "apogee.here");
    leftovers(m, h); g_menu_append_section(m, NULL, G_MENU_MODEL(last)); g_object_unref(last);
    return G_MENU_MODEL(m);
}
static gboolean own_parts(GMenuModel *m) {                                 // the menu has ready-made parts inserted: it can't be rebuilt, they would be lost
    for (int n = 0; n < g_menu_model_get_n_items(m); n++) {
        GVariant *v = g_menu_model_get_item_attribute_value(m, n, "custom", NULL); if (v) { g_variant_unref(v); return TRUE; }
        GMenuModel *in = g_menu_model_get_item_link(m, n, G_MENU_LINK_SECTION); const gboolean yes = in && own_parts(in); g_clear_object(&in); if (yes) return TRUE;
    }
    return FALSE;
}
static void retold(GtkWidget *w) {                                         // "Return" with the word from the key
    static const char *const K[][2] = {{"Return", "Enter"}, {"Question", "?"}};
    if (GTK_IS_LABEL(w) && !strcmp(gtk_widget_get_css_name(w), "accelerator")) { char *t = g_strdup(gtk_label_get_text(GTK_LABEL(w))); for (guint i = 0; i < G_N_ELEMENTS(K); i++) if (g_str_has_suffix(t, K[i][0])) { char *n = g_strdup_printf("%.*s%s", (int)(strlen(t) - strlen(K[i][0])), t, K[i][1]); gtk_label_set_text(GTK_LABEL(w), n); g_free(n); break; } g_free(t);
        const char *u = gtk_label_get_text(GTK_LABEL(w)); if (g_str_has_prefix(u, "Shift+Ctrl+")) { char *n = g_strconcat("Ctrl+Shift+", u + 11, NULL); gtk_label_set_text(GTK_LABEL(w), n); g_free(n); } }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) retold(c);
}
static void picture(GtkWidget *w) {
    if (!strcmp(G_OBJECT_TYPE_NAME(w), "GtkModelButton")) {
        char *t = NULL; g_object_get(w, "text", &t, NULL); const char *pic = NULL;
        for (guint i = 0; i < G_N_ELEMENTS(SAY); i++) if (theirs(t, SAY[i][0])) { g_object_set(w, "text", _(SAY[i][1]), NULL); g_free(t); t = g_strdup(_(SAY[i][1])); break; }
        for (guint i = 0; i < G_N_ELEMENTS(PICS); i++) if (alike(t, _(PICS[i][0]))) pic = PICS[i][1];
        GtkWidget *had = g_object_get_data(G_OBJECT(w), "apogee-pic"); g_free(t);
        if (!had) {
            GtkWidget *at = NULL; for (GtkWidget *c = gtk_widget_get_first_child(w); c && !GTK_IS_LABEL(c); c = gtk_widget_get_next_sibling(c)) at = c;
            had = gtk_image_new(); gtk_image_set_pixel_size(GTK_IMAGE(had), 16); gtk_widget_add_css_class(had, "apogee-pic"); gtk_widget_insert_after(had, w, at);
            g_object_set_data(G_OBJECT(w), "apogee-pic", had); g_signal_connect_swapped(w, "destroy", G_CALLBACK(gtk_widget_unparent), had);
        }
        if (pic) { char *n = g_strdup_printf("apogee-%s-symbolic", pic); gtk_image_set_from_icon_name(GTK_IMAGE(had), n); g_free(n); } else gtk_image_clear(GTK_IMAGE(had));
        return;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) if (!GTK_IS_POPOVER(c)) picture(c);
}
static gboolean pictured(GtkWidget *w) {                                   // does the menu have at least one of our icons: without them no space for icons is needed
    if (!strcmp(G_OBJECT_TYPE_NAME(w), "GtkModelButton")) { char *t = NULL; gboolean yes = FALSE; g_object_get(w, "text", &t, NULL); for (guint i = 0; i < G_N_ELEMENTS(PICS); i++) yes = yes || alike(t, _(PICS[i][0])); g_free(t); return yes; }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) if (!GTK_IS_POPOVER(c) && pictured(c)) return TRUE;
    return FALSE;
}
static GtkWidget *shelf(GtkWidget *w);
static GtkSelectionModel *picks(GtkWidget *l) { return GTK_IS_GRID_VIEW(l) ? gtk_grid_view_get_model(GTK_GRID_VIEW(l)) : GTK_IS_COLUMN_VIEW(l) ? gtk_column_view_get_model(GTK_COLUMN_VIEW(l)) : NULL; }
static void release(GtkWidget *view) { GtkSelectionModel *m = picks(shelf(view)); if (m) gtk_selection_model_unselect_all(m); }      // the folder's own menu: deselect the file, otherwise Delete is still shown for it
static void menu_shown(GtkPopoverMenu *p, Dress *d) {
    GMenuModel *now = gtk_popover_menu_get_menu_model(p); GtkWidget *over = gtk_widget_get_parent(GTK_WIDGET(p));
    if (now && over && !GTK_IS_MENU_BUTTON(over) && !GTK_IS_POPOVER(gtk_widget_get_ancestor(over, GTK_TYPE_POPOVER))) {
        GMenuModel *src = g_object_get_data(G_OBJECT(now), "apogee-own") ? g_object_get_data(G_OBJECT(p), "apogee-src") : now;
        Haul h = {g_ptr_array_new_with_free_func(g_object_unref), g_ptr_array_new_with_free_func(g_object_unref)}; if (src) haul(src, &h);
        const gboolean files = has(&h, "view.rename") || has(&h, "view.properties"), folder = !files && has(&h, "view.select-all");
        if (folder) release(over);
        if (files || folder) {
            if (src != g_object_get_data(G_OBJECT(p), "apogee-src")) g_object_set_data_full(G_OBJECT(p), "apogee-src", g_object_ref(src), g_object_unref);
            GMenuModel *own = files ? for_files(&h) : for_folder(&h, d); g_object_set_data(G_OBJECT(own), "apogee-own", d);
            gtk_popover_menu_set_flags(p, GTK_POPOVER_MENU_NESTED); gtk_popover_menu_set_menu_model(p, own); g_object_unref(own);
        } else if (now && !own_parts(now) && gtk_popover_menu_get_flags(p) != GTK_POPOVER_MENU_NESTED) gtk_popover_menu_set_flags(p, GTK_POPOVER_MENU_NESTED);
        g_ptr_array_unref(h.known); g_ptr_array_unref(h.rest);
    }
    if (pictured(GTK_WIDGET(p))) picture(GTK_WIDGET(p));
    retold(GTK_WIDGET(p));
}

// ---------- renaming in place ----------
// In Nautilus renaming is a popover with a title and a button. Keep only its field and put it right on the name; a click elsewhere accepts the name, Esc restores the old one.
static GtkWidget *label_with(GtkWidget *w, const char *text) {
    if (GTK_IS_LABEL(w) && !g_strcmp0(gtk_label_get_text(GTK_LABEL(w)), text)) return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) { GtkWidget *r = label_with(c, text); if (r) return r; }
    return NULL;
}
static gboolean give_up(gpointer p) { if (gtk_widget_get_mapped(p) && g_object_get_data(p, "apogee-done")) gtk_popover_popdown(p); return G_SOURCE_REMOVE; }
static void accept(GtkPopover *p) {
    if (!gtk_widget_get_mapped(GTK_WIDGET(p)) || !gtk_widget_has_css_class(GTK_WIDGET(p), "apogee-rename") || g_object_get_data(G_OBJECT(p), "apogee-done")) return;
    g_object_set_data(G_OBJECT(p), "apogee-done", p); GtkWidget *entry = find(GTK_WIDGET(p), "GtkEntry");
    if (entry && g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(entry)), g_object_get_data(G_OBJECT(p), "apogee-was"))) {      // Nautilus checks the name with a delay and closes the field itself; if the name is bad, we close it and the old one stays
        g_signal_emit_by_name(entry, "activate"); g_timeout_add_full(G_PRIORITY_DEFAULT, 500, give_up, g_object_ref(p), g_object_unref);
    } else gtk_popover_popdown(p);
}
static void clicked(GtkGestureClick *g, int n, double x, double y, gpointer data) {
    GtkPopover *p = data; GtkWidget *win = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)), *hit = gtk_widget_pick(win, x, y, GTK_PICK_DEFAULT);
    if (gtk_widget_get_mapped(GTK_WIDGET(p)) && !(hit && gtk_widget_is_ancestor(hit, GTK_WIDGET(p)))) accept(p);
}
static void asleep(GtkWindow *w, GParamSpec *s, gpointer p) { if (!gtk_window_is_active(w)) accept(p); }
static void widen(GtkEditable *e, gpointer data) {
    GtkPopover *p = data; const int least = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(p), "apogee-least")); if (!least) return;
    PangoLayout *l = gtk_widget_create_pango_layout(GTK_WIDGET(e), gtk_editable_get_text(e)); int w; pango_layout_get_pixel_size(l, &w, NULL); g_object_unref(l);
    gtk_widget_set_size_request(GTK_WIDGET(e), CLAMP(w + 22, least, MAX(least, 420)), -1);
}
static void narrow(GObject *e, GParamSpec *s, gpointer data) { if (gtk_editable_get_width_chars(GTK_EDITABLE(e)) != 1) gtk_editable_set_width_chars(GTK_EDITABLE(e), 1); }      // Nautilus asks for a field thirty letters wide
static void rename_ready(GtkPopover *p, Dress *d) {                          // before it is first shown: autohide can't be changed on a visible popover
    GtkWidget *entry = find(GTK_WIDGET(p), "GtkEntry"), *box = entry ? gtk_widget_get_parent(entry) : NULL; if (!box || gtk_widget_get_mapped(GTK_WIDGET(p)) || gtk_widget_has_css_class(GTK_WIDGET(p), "apogee-rename")) return;
    gtk_widget_add_css_class(GTK_WIDGET(p), "apogee-rename"); gtk_popover_set_has_arrow(p, FALSE); gtk_popover_set_autohide(p, FALSE); gtk_popover_set_position(p, GTK_POS_BOTTOM);
    g_object_set(box, "margin-start", 0, "margin-end", 0, "margin-top", 0, "margin-bottom", 0, NULL); g_object_set(entry, "margin-bottom", 0, "width-chars", 1, "max-width-chars", 1, NULL);
    for (GtkWidget *c = gtk_widget_get_first_child(box); c; c = gtk_widget_get_next_sibling(c)) if (c != entry && !GTK_IS_REVEALER(c)) gtk_widget_set_visible(c, FALSE);
    GtkGesture *g = gtk_gesture_click_new(); gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), 0); gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(g), GTK_PHASE_CAPTURE); gtk_event_controller_set_name(GTK_EVENT_CONTROLLER(g), "apogee-rename");
    g_signal_connect_object(g, "pressed", G_CALLBACK(clicked), p, 0); gtk_widget_add_controller(d->win, GTK_EVENT_CONTROLLER(g)); g_signal_connect_object(d->win, "notify::is-active", G_CALLBACK(asleep), p, 0);
    g_signal_connect_object(entry, "changed", G_CALLBACK(widen), p, 0); g_signal_connect(entry, "notify::width-chars", G_CALLBACK(narrow), NULL);
}
static void rename_all(GtkWidget *w, Dress *d) { if (!strcmp(G_OBJECT_TYPE_NAME(w), "NautilusRenameFilePopover")) { rename_ready(GTK_POPOVER(w), d); return; } for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) rename_all(c, d); }
static void rename_back(GtkWidget *w) {                                    // the popover is as in GNOME again
    if (!strcmp(G_OBJECT_TYPE_NAME(w), "NautilusRenameFilePopover") && gtk_widget_has_css_class(w, "apogee-rename")) {
        GtkWidget *entry = find(w, "GtkEntry"), *box = gtk_widget_get_parent(entry); if (gtk_widget_get_mapped(w)) gtk_popover_popdown(GTK_POPOVER(w));
        gtk_widget_remove_css_class(w, "apogee-rename"); gtk_popover_set_has_arrow(GTK_POPOVER(w), TRUE); gtk_popover_set_autohide(GTK_POPOVER(w), TRUE); g_signal_handlers_disconnect_by_func(entry, narrow, NULL); g_signal_handlers_disconnect_by_func(entry, widen, w);
        g_object_set(box, "margin-start", 18, "margin-end", 18, "margin-top", 18, "margin-bottom", 18, NULL); g_object_set(entry, "margin-bottom", 12, "width-chars", 30, "max-width-chars", -1, NULL); gtk_widget_set_size_request(entry, -1, -1); gtk_entry_set_alignment(GTK_ENTRY(entry), 0);
        for (GtkWidget *c = gtk_widget_get_first_child(box); c; c = gtk_widget_get_next_sibling(c)) gtk_widget_set_visible(c, TRUE);
        return;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) rename_back(c);
}
static void rename_shown(GtkPopover *p, Dress *d) {
    GtkWidget *entry = find(GTK_WIDGET(p), "GtkEntry"), *box = entry ? gtk_widget_get_parent(entry) : NULL, *over = gtk_widget_get_parent(GTK_WIDGET(p)); GdkRectangle r; graphene_rect_t b;
    if (!box || !over || !gtk_widget_has_css_class(GTK_WIDGET(p), "apogee-rename") || !gtk_popover_get_pointing_to(p, &r)) return;
    const char *name = gtk_editable_get_text(GTK_EDITABLE(entry)); GtkWidget *cell = gtk_widget_pick(over, r.x + r.width / 2., r.y + r.height / 2., GTK_PICK_INSENSITIVE), *label = NULL;
    for (int i = 0; cell && cell != over && i < 7 && !label; i++, cell = gtk_widget_get_parent(cell)) if (!GTK_IS_GRID_VIEW(cell) && !GTK_IS_LIST_VIEW(cell) && !GTK_IS_COLUMN_VIEW(cell)) label = label_with(cell, name);
    if (!label || !gtk_widget_compute_bounds(label, over, &b)) return;
    const gboolean grid = gtk_widget_get_ancestor(label, GTK_TYPE_GRID_VIEW) != NULL;
    g_object_set_data(G_OBJECT(p), "apogee-done", NULL); g_object_set_data_full(G_OBJECT(p), "apogee-was", g_strdup(name), g_free);
    int w; g_object_set_data(G_OBJECT(p), "apogee-least", GINT_TO_POINTER(grid ? (int)b.size.width + 8 : 180)); widen(GTK_EDITABLE(entry), p); gtk_widget_get_size_request(entry, &w, NULL); gtk_entry_set_alignment(GTK_ENTRY(entry), grid ? .5 : 0);
    const GdkRectangle at = {grid ? (int)b.origin.x : (int)b.origin.x - 10, (int)b.origin.y - 6, grid ? (int)b.size.width : w, 1}; gtk_popover_set_pointing_to(p, &at);
    int from = 0, to = -1; gtk_editable_get_selection_bounds(GTK_EDITABLE(entry), &from, &to); gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry)); if (to > from) gtk_editable_select_region(GTK_EDITABLE(entry), from, to);
}
static Dress *dress_of(GtkWidget *w) { GtkRoot *r = gtk_widget_get_root(w); return on && r ? g_hash_table_lookup(dressed, r) : NULL; }
static GtkWidget *pop_button(GtkWidget *w) {
    if (GTK_IS_BUTTON(w) && gtk_widget_get_visible(w) && !g_strcmp0(gtk_button_get_icon_name(GTK_BUTTON(w)), "external-link-symbolic")) return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) { GtkWidget *r = pop_button(c); if (r) return r; }
    return NULL;
}
static gboolean pop_out(gpointer w) {
    GtkWidget *b = pop_button(w), *sheet = gtk_widget_get_ancestor(w, ADW_TYPE_DIALOG); if (b) g_signal_emit_by_name(b, "clicked"); else if (sheet) gtk_widget_set_opacity(sheet, 1);
    return G_SOURCE_REMOVE;
}
static void stir(GtkWidget *win);
static gboolean mapped(GSignalInvocationHint *h, guint n, const GValue *v, gpointer data) {
    GtkWidget *w = g_value_get_object(v); if (!strcmp(G_OBJECT_TYPE_NAME(w), "NautilusPropertiesWidget")) {      // a sheet over the folder: the sidebar asks for Properties past us. The sheet has its own "open in a window" button, press it right away
        GtkWidget *sheet = gtk_widget_get_ancestor(w, ADW_TYPE_DIALOG); if (dress_of(w) && sheet) { gtk_widget_set_opacity(sheet, 0); g_idle_add_full(G_PRIORITY_HIGH, pop_out, g_object_ref(w), g_object_unref); }
        return TRUE;
    }
    if (!strcmp(G_OBJECT_TYPE_NAME(w), "NautilusFilesView")) { Dress *d = dress_of(w); if (d) { rename_all(w, d); stir(d->win); } return TRUE; }
    if (!GTK_IS_POPOVER(w)) return TRUE;
    Dress *d = dress_of(w); if (!d) return TRUE;
    if (GTK_IS_POPOVER_MENU(w)) menu_shown(GTK_POPOVER_MENU(w), d); else if (!strcmp(G_OBJECT_TYPE_NAME(w), "NautilusRenameFilePopover")) rename_shown(GTK_POPOVER(w), d);
    return TRUE;
}

// ---------- our own commands ----------
static char *called;                                                       // name of the file whose Properties were requested: it becomes the window title
static GList *chosen(Dress *d) { GObject *slot = NULL; gpointer list = NULL; g_object_get(d->win, "active-slot", &slot, NULL); if (slot && g_object_class_find_property(G_OBJECT_GET_CLASS(slot), "selection")) g_object_get(slot, "selection", &list, NULL); g_clear_object(&slot); return list; }
static void show_props(Dress *d, GStrvBuilder *b) {                        // ask Nautilus itself, but as another program: then Properties opens in its own window, not as a sheet over the folder
    char **uris = g_strv_builder_end(b); g_strv_builder_unref(b); g_clear_pointer(&called, g_free);
    if (uris[0] && !uris[1]) { GFile *f = g_file_new_for_uri(uris[0]); char *n = g_file_get_basename(f); called = n && *n != '/' ? g_filename_display_name(n) : NULL; g_free(n); g_object_unref(f); }
    GDBusConnection *bus = g_application_get_dbus_connection(g_application_get_default());
    if (bus && *uris) g_dbus_connection_call(bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItemProperties", g_variant_new("(^ass)", uris, ""), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
    g_strfreev(uris);
}
static void here(GSimpleAction *a, GVariant *v, gpointer data) {
    Dress *d = data; GObject *slot = NULL; GFile *f = NULL; g_object_get(d->win, "active-slot", &slot, NULL); if (slot) g_object_get(slot, "location", &f, NULL); if (!f) return;
    GStrvBuilder *b = g_strv_builder_new(); char *u = g_file_get_uri(f); g_strv_builder_add(b, u); g_free(u); show_props(d, b); g_object_unref(f); g_object_unref(slot);
}
static void props(GSimpleAction *a, GVariant *v, gpointer data) {
    GStrvBuilder *b = g_strv_builder_new(); int n = 0; for (GList *i = chosen(data); i; i = i->next, n++) { char *u = nautilus_file_info_get_uri(i->data); g_strv_builder_add(b, u); g_free(u); }
    if (n) show_props(data, b); else { g_strv_builder_unref(b); here(a, v, data); }
}
static void copy_path(GSimpleAction *a, GVariant *v, gpointer data) {
    Dress *d = data; GString *s = g_string_new(NULL);
    for (GList *i = chosen(d); i; i = i->next) { GFile *f = nautilus_file_info_get_location(i->data); char *p = g_file_get_parse_name(f); g_string_append_printf(s, "%s%s", s->len ? "\n" : "", p); g_free(p); g_object_unref(f); }
    if (s->len) gdk_clipboard_set_text(gtk_widget_get_clipboard(d->win), s->str);
    g_string_free(s, TRUE);
}

// ---------- status bar ----------
// In GNOME the number of selected items is a badge over the files that covers the last name. Here it is a line below the folder: how many in total, how many selected and their size.
static GtkWidget *shelf(GtkWidget *w) {                                    // the file list itself, tiles or rows
    if ((GTK_IS_GRID_VIEW(w) || GTK_IS_COLUMN_VIEW(w)) && gtk_widget_get_mapped(w)) return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) { GtkWidget *r = shelf(c); if (r) return r; }
    return NULL;
}
static void bars(GtkWidget *w, gboolean show) {
    if (!strcmp(G_OBJECT_TYPE_NAME(w), "NautilusFloatingBar")) { gtk_widget_set_opacity(w, show); gtk_widget_set_can_target(w, show); return; }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) bars(c, show);
}
static void heed(gpointer from, GtkWidget *win) {                           // watch only once, even if the interface was switched back and forth
    if (!from || g_object_get_data(from, "apogee-heed")) return;
    g_object_set_data(from, "apogee-heed", win); g_signal_connect_object(from, "notify", G_CALLBACK(stir), win, G_CONNECT_SWAPPED);
}
static void read_bar(GtkWidget *w, char **says, char **more) {              // the badge's properties are write-only, so read its labels
    if (GTK_IS_LABEL(w)) { char **to = *says ? more : says; if (!*to) *to = g_strdup(gtk_label_get_text(GTK_LABEL(w))); return; }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) read_bar(c, says, more);
}
static void forget(Dress *d) { if (d->files) g_signal_handlers_disconnect_by_func(d->files, stir, d->win); g_clear_object(&d->files); }
// "1 item selected", "3 items selected": a bare number next to the size would read as a fraction.
static char *chose(guint n) { return g_strdup_printf(ngettext("%'u item selected", "%'u items selected", n), n); }
static gboolean tally(gpointer win) {
    Dress *d = g_hash_table_lookup(dressed, win); if (!d) return G_SOURCE_REMOVE;
    d->soon = 0; GtkWidget *slot = NULL; g_object_get(win, "active-slot", &slot, NULL); if (!slot) return G_SOURCE_REMOVE;
    GtkWidget *view = shelf(slot), *bar = find(slot, "NautilusFloatingBar"); heed(slot, win); heed(bar, win); if (bar) bars(bar, FALSE);
    GListModel *all = !view ? NULL : G_LIST_MODEL(GTK_IS_GRID_VIEW(view) ? gtk_grid_view_get_model(GTK_GRID_VIEW(view)) : gtk_column_view_get_model(GTK_COLUMN_VIEW(view)));
    if (all != d->files) { forget(d); if (all) { d->files = g_object_ref(all); g_signal_connect_object(all, "items-changed", G_CALLBACK(stir), win, G_CONNECT_SWAPPED); } }
    const guint count = all ? g_list_model_get_n_items(all) : 0;
    char *total = all ? g_strdup_printf(ngettext("%'u item", "%'u items", count), count) : g_strdup(""), *says = NULL, *more = NULL, *picked = NULL;
    GList *sel = all ? chosen(d) : NULL; const guint n = g_list_length(sel); gsize mark = 0; for (GList *i = sel; i; i = i->next) mark += GPOINTER_TO_SIZE(i->data);
    if (bar) read_bar(bar, &says, &more);
    // Nautilus computes the size a bit later than the selection: while it is still the old one, don't show it. Equal sizes are recognized because it doesn't change later either.
    const gint64 now = g_get_monotonic_time(); if (mark != d->mark && mark != d->held) { d->held = mark; d->till = now + 400000; }
    if (n && mark != d->mark && now < d->till && more && !g_strcmp0(more, d->size)) { d->soon = g_timeout_add((d->till - now) / 1000 + 1, tally, win); g_clear_pointer(&more, g_free); }
    else { d->mark = mark; g_free(d->size); d->size = g_strdup(more); }
    if (n) {
        if (more && *more == '(' && g_str_has_suffix(more, ")")) { more[strlen(more) - 1] = 0; char *c = chose(n); picked = g_strdup_printf("%s, %s", c, more + 1); g_free(c); }
        else picked = chose(n);
    } else if (bar && gtk_widget_get_visible(bar)) picked = g_strdup(says);      // "Loading…", "Searching…"
    gtk_label_set_text(GTK_LABEL(d->total), total); gtk_label_set_text(GTK_LABEL(d->picked), picked ? picked : "");
    g_free(total); g_free(says); g_free(more); g_free(picked); g_object_unref(slot);
    return G_SOURCE_REMOVE;
}
static void stir(GtkWidget *win) { Dress *d = on ? g_hash_table_lookup(dressed, win) : NULL; if (d && d->soon && g_get_monotonic_time() < d->till) { g_source_remove(d->soon); d->soon = 0; } if (d && !d->soon) d->soon = g_timeout_add(30, tally, win); }
static GtkWidget *strip(Dress *d) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24); gtk_widget_add_css_class(row, "apogee-strip");
    GtkWidget **all[] = {&d->total, &d->picked};
    for (int i = 0; i < 2; i++) { *all[i] = gtk_label_new(""); gtk_label_set_ellipsize(GTK_LABEL(*all[i]), PANGO_ELLIPSIZE_END); gtk_box_append(GTK_BOX(row), *all[i]); }
    g_signal_connect_object(d->win, "notify::active-slot", G_CALLBACK(stir), d->win, G_CONNECT_SWAPPED); stir(d->win);
    return row;
}

// ---------- window ----------
static void gone(gpointer data, GObject *win) { g_hash_table_remove(dressed, win); }
static void let_go(gpointer data) { Dress *d = data; g_free(d->size); if (d->soon) g_source_remove(d->soon); forget(d); if (d->room) g_object_remove_weak_pointer(G_OBJECT(d->room), (gpointer *)&d->room); g_clear_object(&d->create); g_clear_object(&d->path); g_free(d); }

// A tab with a folder icon; the plus stands right after the last tab.
static void room_measure(GtkWidget *w, GtkOrientation o, int size, int *min, int *nat, int *b0, int *b1) {
    gtk_widget_measure(gtk_widget_get_first_child(w), o, size, min, nat, NULL, NULL);
    if (o == GTK_ORIENTATION_HORIZONTAL) *nat = MAX(*min, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "wide")));
}
static void room_place(GtkWidget *w, int wide, int high, int base) { gtk_widget_allocate(gtk_widget_get_first_child(w), wide, high, base, NULL); }
static void count(Dress *d) { if (!d->room) return; g_object_set_data(G_OBJECT(d->room), "wide", GINT_TO_POINTER(24 + 216 * MAX(1, adw_tab_view_get_n_pages(d->view)))); gtk_widget_queue_resize(d->room); }
static void paged(AdwTabView *v, AdwTabPage *p, int at, gpointer data) {
    if (p && !adw_tab_page_get_icon(p)) { GIcon *i = g_themed_icon_new("folder"); adw_tab_page_set_icon(p, i); g_object_unref(i); }
    count(data);
}
static void unpaged(AdwTabView *v, AdwTabPage *p, int at, gpointer data) { count(data); }

static void measure(GtkWidget *bar, gpointer data) { Dress *d = data; if (!d->full) gtk_widget_measure(bar, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &d->full, NULL, NULL); }

// GNOME folds a narrow window its own way: moves the arrows to the bottom and hides the tabs. In Explorer everything stays in place and only the labels shrink.
static void keep(GObject *o, GParamSpec *p, gpointer data) {
    gboolean now; const gboolean want = !strcmp(p->name, "show-history-controls") || !strcmp(p->name, "visible");
    g_object_get(o, p->name, &now, NULL); if (now != want) g_object_set(o, p->name, want, NULL);
}
// Nautilus makes the path parts bold itself, bypassing the stylesheet.
static void plain(GtkWidget *w) {
    if (GTK_IS_LABEL(w)) {
        PangoAttrList *was = gtk_label_get_attributes(GTK_LABEL(w));
        if (was) { g_object_set_data_full(G_OBJECT(w), "apogee-was", pango_attr_list_ref(was), (GDestroyNotify)pango_attr_list_unref); gtk_label_set_attributes(GTK_LABEL(w), NULL); }
        if (!g_strcmp0(gtk_label_get_text(GTK_LABEL(w)), "/")) gtk_label_set_text(GTK_LABEL(w), "›");
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) plain(c);
}
static void as_was(GtkWidget *w) {
    if (GTK_IS_LABEL(w)) {
        PangoAttrList *was = g_object_get_data(G_OBJECT(w), "apogee-was"); if (was) { gtk_label_set_attributes(GTK_LABEL(w), was); g_object_set_data(G_OBJECT(w), "apogee-was", NULL); }
        if (!g_strcmp0(gtk_label_get_text(GTK_LABEL(w)), "›")) gtk_label_set_text(GTK_LABEL(w), "/");
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) as_was(c);
}
static GtkWidget *steps(GtkWidget *toolbar) { GtkWidget *way = find(find(toolbar, "NautilusPathBar"), "GtkViewport"); return way ? gtk_widget_get_first_child(way) : NULL; }
static gboolean plain_soon(gpointer w) { plain(w); return G_SOURCE_REMOVE; }
static void stepped(GListModel *l, guint at, guint left, guint came, gpointer way) { if (came) g_idle_add_full(G_PRIORITY_HIGH, plain_soon, g_object_ref(way), g_object_unref); }
static void squeeze(Dress *d) {
    const gboolean narrow = adw_overlay_split_view_get_collapsed(ADW_OVERLAY_SPLIT_VIEW(d->split)), asks = d->ask && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(d->find));
    gtk_widget_set_visible(d->again, !narrow);
    if (d->ask) { gtk_widget_set_visible(d->ask, !narrow && !asks); gtk_widget_set_halign(gtk_button_get_child(GTK_BUTTON(d->find)), narrow || asks ? GTK_ALIGN_CENTER : GTK_ALIGN_FILL); gtk_image_set_from_icon_name(GTK_IMAGE(gtk_widget_get_next_sibling(d->ask)), asks ? "window-close-symbolic" : "apogee-search-symbolic"); gtk_widget_set_tooltip_text(d->find, asks ? _("Close search (Esc)") : _("Search this folder (Ctrl+F)"));
        if (narrow || asks) gtk_widget_remove_css_class(d->find, "apogee-find"); else gtk_widget_add_css_class(d->find, "apogee-find"); }
}

// The window contents are moved. Focus is dropped meanwhile: otherwise GTK gives it to the list again and the first folder gets selected by itself.
// If it was in a menu, in the rename popover or on our button, those are gone: the list gets focus, and its selection doesn't change.
static GtkWidget *lift(GtkWidget *win) { GtkWidget *f = gtk_window_get_focus(GTK_WINDOW(win)); if (f) { g_object_ref(f); gtk_window_set_focus(GTK_WINDOW(win), NULL); } return f; }
static void put(GtkWidget *win, GtkWidget *f) {
    if (!f) return;
    GtkWidget *l = NULL;
    if (gtk_widget_get_root(f) == GTK_ROOT(win) && !gtk_widget_get_ancestor(f, GTK_TYPE_POPOVER)) gtk_window_set_focus(GTK_WINDOW(win), f);
    else if ((l = shelf(win))) {
        GtkBitset *was = picks(l) ? gtk_selection_model_get_selection(picks(l)) : NULL; const gboolean none = was && gtk_bitset_is_empty(was); g_clear_pointer(&was, gtk_bitset_unref);
        gtk_widget_grab_focus(l); if (none) release(win);
    }
    g_object_unref(f);
}

static void dress(GtkWidget *win) {
    if (!on || g_hash_table_contains(dressed, win) || g_strcmp0(G_OBJECT_TYPE_NAME(win), "NautilusWindow")) return;
    GtkWidget *split = find(win, "AdwOverlaySplitView"), *overview = find(win, "AdwTabOverview"); if (!split || !overview) return;
    GtkWidget *side = adw_overlay_split_view_get_sidebar(ADW_OVERLAY_SPLIT_VIEW(split)), *content = adw_overlay_split_view_get_content(ADW_OVERLAY_SPLIT_VIEW(split));
    GtkWidget *toolbar = find(content, "NautilusToolbar"), *tabs = find(content, "AdwTabBar"), *head = find(toolbar, "AdwHeaderBar");
    if (!ADW_IS_TOOLBAR_VIEW(side) || !ADW_IS_TOOLBAR_VIEW(content) || !toolbar || !tabs || !head || adw_tab_overview_get_child(ADW_TAB_OVERVIEW(overview)) != split) return;

    Dress *d = g_new0(Dress, 1);
    *d = (Dress){.win = win, .overview = overview, .split = split, .toolbar = toolbar, .tabs = tabs, .find = find_action(toolbar, "slot.search-visible"), .side = ADW_TOOLBAR_VIEW(side), .content = ADW_TOOLBAR_VIEW(content), .head = ADW_HEADER_BAR(head)};
    g_hash_table_insert(dressed, win, d); g_object_weak_ref(G_OBJECT(win), gone, NULL);

    GtkWidget *held = lift(win);
    g_object_ref(split); g_object_ref(toolbar); g_object_ref(tabs);
    adw_toolbar_view_remove(d->content, toolbar); adw_toolbar_view_remove(d->content, tabs);
    adw_toolbar_view_set_reveal_top_bars(d->side, FALSE);

    // tabs and window buttons
    GtkWidget *grip = gtk_window_handle_new(), *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *plus = act("apogee-plus-symbolic", _("New tab (Ctrl+T)"), "win.new-tab"), *room = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_image_set_pixel_size(GTK_IMAGE(gtk_button_get_child(GTK_BUTTON(plus))), 16); gtk_widget_set_valign(plus, GTK_ALIGN_CENTER);
    adw_tab_bar_set_autohide(ADW_TAB_BAR(tabs), FALSE); adw_tab_bar_set_expand_tabs(ADW_TAB_BAR(tabs), FALSE);
    gtk_widget_set_hexpand(room, TRUE); gtk_widget_set_size_request(room, 48, -1);
    d->view = adw_tab_bar_get_view(ADW_TAB_BAR(tabs)); d->room = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); g_object_add_weak_pointer(G_OBJECT(d->room), (gpointer *)&d->room); gtk_box_append(GTK_BOX(d->room), tabs); gtk_widget_set_hexpand(d->room, FALSE);
    gtk_widget_set_layout_manager(d->room, gtk_custom_layout_new(NULL, room_measure, room_place));
    g_signal_connect(d->view, "page-attached", G_CALLBACK(paged), d); g_signal_connect(d->view, "page-detached", G_CALLBACK(unpaged), d);
    for (int i = 0; i < adw_tab_view_get_n_pages(d->view); i++) paged(d->view, adw_tab_view_get_nth_page(d->view, i), i, d);
    count(d);
    gtk_box_append(GTK_BOX(top), d->room); gtk_box_append(GTK_BOX(top), plus); gtk_box_append(GTK_BOX(top), room); gtk_box_append(GTK_BOX(top), gtk_window_controls_new(GTK_PACK_END));
    g_object_bind_property(tabs, "visible", plus, "visible", G_BINDING_SYNC_CREATE);
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(grip), top); gtk_widget_add_css_class(grip, "apogee-tabs");

    // address bar
    adw_header_bar_set_show_start_title_buttons(d->head, FALSE); adw_header_bar_set_show_end_title_buttons(d->head, FALSE);
    adw_header_bar_pack_start(d->head, d->up = act("apogee-up-symbolic", _("Up one folder (Alt+↑)"), "slot.up")); adw_header_bar_pack_start(d->head, d->again = act("apogee-update-symbolic", _("Refresh (F5)"), "slot.reload"));
    g_object_set(toolbar, "show-view-controls", FALSE, NULL); gtk_widget_add_css_class(toolbar, "apogee-address");
    if (GTK_IS_TOGGLE_BUTTON(d->find)) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *word = gtk_label_new(_("Search"));
        gtk_widget_set_hexpand(word, TRUE); gtk_label_set_xalign(GTK_LABEL(word), 0); gtk_box_append(GTK_BOX(row), word); gtk_box_append(GTK_BOX(row), icon("apogee-search-symbolic"));
        gtk_image_set_pixel_size(GTK_IMAGE(gtk_widget_get_last_child(row)), 16);
        gtk_widget_set_hexpand(gtk_widget_get_parent(d->find), FALSE); d->ask = word; gtk_button_set_child(GTK_BUTTON(d->find), row); g_signal_connect_swapped(d->find, "notify::active", G_CALLBACK(squeeze), d);
    }
    GtkWidget *way = steps(toolbar);
    if (way) { d->path = gtk_widget_observe_children(way); g_signal_connect(d->path, "items-changed", G_CALLBACK(stepped), way); plain(way); }
    if ((d->entry = find(toolbar, "NautilusLocationEntry"))) { d->chars = gtk_editable_get_max_width_chars(GTK_EDITABLE(d->entry)); gtk_editable_set_max_width_chars(GTK_EDITABLE(d->entry), 600); }      // the address bar over the full width, not 785 px in the middle
    if ((d->dots = find(find(toolbar, "NautilusPathBar"), "GtkMenuButton"))) gtk_widget_set_visible(d->dots, FALSE);
    d->foot = find(content, "GtkActionBar");
    g_object_set(toolbar, "show-history-controls", TRUE, NULL); g_object_set(tabs, "visible", TRUE, NULL);
    g_signal_connect(toolbar, "notify::show-view-controls", G_CALLBACK(keep), d); g_signal_connect(toolbar, "notify::show-history-controls", G_CALLBACK(keep), d); g_signal_connect(tabs, "notify::visible", G_CALLBACK(keep), d);
    if (d->foot) { g_object_set(d->foot, "revealed", FALSE, NULL); g_signal_connect(d->foot, "notify::revealed", G_CALLBACK(keep), d); }
    g_signal_connect_swapped(split, "notify::collapsed", G_CALLBACK(squeeze), d); squeeze(d);

    static const GActionEntry own[] = {{"properties", props}, {"here", here}, {"copy-path", copy_path}};
    GSimpleActionGroup *deeds = g_simple_action_group_new(); g_action_map_add_action_entries(G_ACTION_MAP(deeds), own, G_N_ELEMENTS(own), d); gtk_widget_insert_action_group(win, "apogee", G_ACTION_GROUP(deeds)); g_object_unref(deeds);
    d->keys = gtk_shortcut_controller_new(); gtk_event_controller_set_propagation_phase(d->keys, GTK_PHASE_CAPTURE);      // before Nautilus handles them
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(d->keys), gtk_shortcut_new(gtk_shortcut_trigger_parse_string("<Alt>Return"), gtk_named_action_new("apogee.properties")));
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(d->keys), gtk_shortcut_new(gtk_shortcut_trigger_parse_string("<Control><Shift>c"), gtk_named_action_new("apogee.copy-path")));
    gtk_widget_add_controller(win, d->keys);
    gtk_widget_get_size_request(win, &d->least[0], &d->least[1]); gtk_widget_set_size_request(win, 560, 360);      // any narrower and the window buttons and commands go off the edge

    d->outer = adw_toolbar_view_new(); gtk_widget_add_css_class(d->outer, "apogee-explorer");
    GtkWidget *row = commands(d);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(d->outer), grip); adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(d->outer), toolbar); adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(d->outer), row); adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(d->outer), strip(d));
    adw_tab_overview_set_child(ADW_TAB_OVERVIEW(overview), NULL);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(d->outer), split);
    adw_tab_overview_set_child(ADW_TAB_OVERVIEW(overview), d->outer);
    rename_all(win, d);
    if (gtk_widget_get_mapped(d->bar)) measure(d->bar, d); else g_signal_connect(d->bar, "map", G_CALLBACK(measure), d);
    put(win, held);
    g_object_unref(split); g_object_unref(toolbar); g_object_unref(tabs);
}

// The user changed the interface: put the window back the way GNOME designed it.
static void undress(Dress *d) {
    GtkWidget *held = lift(d->win);
    rename_back(d->win); bars(d->win, TRUE); g_signal_handlers_disconnect_by_func(d->win, stir, d->win);
    GtkWidget *mine[] = {d->split, d->toolbar, d->tabs, d->foot, d->find}; for (guint i = 0; i < G_N_ELEMENTS(mine); i++) if (mine[i]) g_signal_handlers_disconnect_by_data(mine[i], d);
    GtkWidget *split = g_object_ref(d->split), *toolbar = g_object_ref(d->toolbar), *tabs = g_object_ref(d->tabs);
    g_object_ref(d->outer); adw_tab_overview_set_child(ADW_TAB_OVERVIEW(d->overview), NULL);      // take a reference first, then remove: nobody else holds our wrapper
    adw_toolbar_view_remove(ADW_TOOLBAR_VIEW(d->outer), toolbar); gtk_box_remove(GTK_BOX(d->room), tabs); g_signal_handlers_disconnect_by_data(d->view, d);
    for (int i = 0; i < adw_tab_view_get_n_pages(d->view); i++) adw_tab_page_set_icon(adw_tab_view_get_nth_page(d->view, i), NULL);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(d->outer), NULL);
    adw_tab_bar_set_autohide(ADW_TAB_BAR(tabs), TRUE); adw_tab_bar_set_expand_tabs(ADW_TAB_BAR(tabs), TRUE);
    if (d->entry) gtk_editable_set_max_width_chars(GTK_EDITABLE(d->entry), d->chars);
    if (d->dots) gtk_widget_set_visible(d->dots, TRUE);
    GtkWidget *way = steps(toolbar); if (way) { if (d->path) g_signal_handlers_disconnect_by_data(d->path, way); as_was(way); }
    gtk_widget_remove_controller(d->win, d->keys); gtk_widget_insert_action_group(d->win, "apogee", NULL); gtk_widget_set_size_request(d->win, d->least[0], d->least[1]);
    adw_header_bar_remove(d->head, d->up); adw_header_bar_remove(d->head, d->again);
    adw_header_bar_set_show_start_title_buttons(d->head, TRUE); adw_header_bar_set_show_end_title_buttons(d->head, TRUE);
    g_object_set(toolbar, "show-view-controls", TRUE, NULL); gtk_widget_remove_css_class(toolbar, "apogee-address");
    if (d->ask) { gtk_button_set_icon_name(GTK_BUTTON(d->find), "nautilus-folder-search-symbolic"); gtk_widget_remove_css_class(d->find, "apogee-find"); gtk_widget_set_tooltip_text(d->find, NULL); }
    adw_toolbar_view_add_top_bar(d->content, toolbar); adw_toolbar_view_add_top_bar(d->content, tabs); adw_toolbar_view_set_reveal_top_bars(d->side, TRUE);
    adw_tab_overview_set_child(ADW_TAB_OVERVIEW(d->overview), split);
    put(d->win, held);
    g_object_unref(d->outer); g_object_unref(split); g_object_unref(toolbar); g_object_unref(tabs);
    g_object_weak_unref(G_OBJECT(d->win), gone, NULL); g_hash_table_remove(dressed, d->win);
}

// ---------- the look ----------
// Folders on the left are added once, while there are no bookmarks yet. If the user removes them, they don't come back.
static void settle(void) {
    char *marks = g_build_filename(g_get_user_config_dir(), "gtk-3.0", "bookmarks", NULL), *dir = g_path_get_dirname(marks);
    if (!g_file_test(marks, G_FILE_TEST_EXISTS) && g_mkdir_with_parents(dir, 0755) == 0) {
        static const GUserDirectory want[] = {G_USER_DIRECTORY_DESKTOP, G_USER_DIRECTORY_DOWNLOAD, G_USER_DIRECTORY_DOCUMENTS, G_USER_DIRECTORY_PICTURES, G_USER_DIRECTORY_MUSIC, G_USER_DIRECTORY_VIDEOS};
        GString *text = g_string_new(NULL);
        for (guint i = 0; i < G_N_ELEMENTS(want); i++) {
            const char *p = g_get_user_special_dir(want[i]); char *uri;
            if (!p || !g_strcmp0(p, g_get_home_dir()) || !g_file_test(p, G_FILE_TEST_IS_DIR) || !(uri = g_filename_to_uri(p, NULL, NULL))) continue;
            g_string_append_printf(text, "%s\n", uri); g_free(uri);
        }
        g_file_set_contents(marks, text->str, -1, NULL); g_string_free(text, TRUE);
    }
    g_free(marks); g_free(dir);
}
// Properties is a small window: it has a title, and its only button is close.
static gboolean unfocus(gpointer w) {                                      // a label that gets focus is selected completely
    GtkWidget *f = gtk_window_get_focus(w); int a, b; if (GTK_IS_LABEL(f) && gtk_label_get_selection_bounds(GTK_LABEL(f), &a, &b)) gtk_label_select_region(GTK_LABEL(f), 0, 0);
    if (!f || GTK_IS_LABEL(f)) gtk_window_set_focus(w, NULL);
    return G_SOURCE_REMOVE;
}
static void one_button(GtkWidget *w) { if (ADW_IS_HEADER_BAR(w)) adw_header_bar_set_decoration_layout(ADW_HEADER_BAR(w), ":close"); for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) one_button(c); }
static void name_props(GtkWidget *win) {
    if (!on || !ADW_IS_WINDOW(win) || !find(win, "NautilusPropertiesWidget")) return;
    char *t = called ? g_strdup_printf(_("Properties: %s"), called) : g_strdup(_("Properties")); gtk_window_set_title(GTK_WINDOW(win), t);
    GtkWidget *nav = find(win, "AdwNavigationView"); AdwNavigationPage *page = nav ? adw_navigation_view_find_page(ADW_NAVIGATION_VIEW(nav), "main") : NULL; GtkWidget *head = page ? find(GTK_WIDGET(page), "AdwHeaderBar") : NULL;
    if (head && !adw_header_bar_get_show_title(ADW_HEADER_BAR(head))) {                    // the window title on the left, the star for favorites after it
        GtkWidget *l = gtk_label_new(t); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END); gtk_label_set_max_width_chars(GTK_LABEL(l), 36); gtk_widget_add_css_class(l, "apogee-title"); adw_header_bar_pack_start(ADW_HEADER_BAR(head), l);
        GtkWidget *row = gtk_widget_get_parent(l); if (GTK_IS_BOX(row)) gtk_box_reorder_child_after(GTK_BOX(row), l, NULL);
    }
    g_free(t); g_clear_pointer(&called, g_free);
    one_button(win); for (int i = 0; i < 3; i++) g_timeout_add_full(G_PRIORITY_DEFAULT, 60 + i * 140, unfocus, g_object_ref(win), g_object_unref);      // otherwise the file name opens selected
}
static gboolean dress_soon(gpointer win) { if (g_list_model_get_n_items(gtk_window_get_toplevels())) { dress(win); name_props(win); } return G_SOURCE_REMOVE; }
static void appeared(GListModel *all, guint at, guint gone_, guint came, gpointer data) {
    for (guint i = at; i < at + came; i++) { GtkWidget *w = g_list_model_get_item(all, i); g_idle_add_full(G_PRIORITY_HIGH, dress_soon, w, g_object_unref); }      // the window itself is still empty at this moment
}
static void read_sheet(void) {
    char *path = g_build_filename(g_get_user_config_dir(), "apogee", "gtk.css", NULL), *text = NULL; g_file_get_contents(path, &text, NULL, NULL);
    const gboolean now = text && strstr(text, "apogee-files: explorer");
    if (text && now != on) {
        on = now;
        if (on) { settle(); appeared(gtk_window_get_toplevels(), 0, 0, g_list_model_get_n_items(gtk_window_get_toplevels()), NULL); }
        else { GList *all = g_hash_table_get_values(dressed); for (GList *i = all; i; i = i->next) undress(i->data); g_list_free(all); }
    }
    g_free(path); g_free(text);
}

// ---------- Nautilus ----------
G_MODULE_EXPORT void nautilus_module_initialize(GTypeModule *module) {
    if (!gdk_display_get_default()) return;
    g_type_module_use(module);                                   // the extension's code keeps windows: it must not be unloaded
    bindtextdomain(GETTEXT_PACKAGE, g_getenv("TEXTDOMAINDIR") ? g_getenv("TEXTDOMAINDIR") : LOCALEDIR); bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    dressed = g_hash_table_new_full(NULL, NULL, NULL, let_go);
    gtk_icon_theme_add_resource_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), "/org/apogee/files/icons");
    // The common module ui/gtk changes the look on the fly and tells us right away: colors and layout change in one frame.
    if (g_signal_lookup("apogee-dressed", GTK_TYPE_SETTINGS)) g_signal_connect(gtk_settings_get_default(), "apogee-dressed", G_CALLBACK(read_sheet), NULL);
    g_signal_connect(gtk_window_get_toplevels(), "items-changed", G_CALLBACK(appeared), NULL);
    g_type_class_ref(GTK_TYPE_WIDGET); g_signal_add_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET), 0, mapped, NULL, NULL);
    read_sheet();
}
G_MODULE_EXPORT void nautilus_module_shutdown(void) {}
G_MODULE_EXPORT void nautilus_module_list_types(const GType **types, int *n) { static const GType none[1] = {0}; *types = none; *n = 0; }
