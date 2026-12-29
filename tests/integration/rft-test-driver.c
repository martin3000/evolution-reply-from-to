/*
 * In-process test driver for evolution-reply-from-to.
 *
 * Loaded into Evolution as a GTK module (GTK_MODULES=/abs/path/to/this.so),
 * so it needs no installation and drives Evolution through its real
 * actions instead of simulated key presses. It runs each case, records the
 * state of the resulting composer as one JSON object per line in
 * $RFT_RESULT and exits Evolution afterwards. run-tests.py sets up the
 * isolated environment and checks the records.
 *
 * Environment:
 *   RFT_RESULT   output file (JSON lines), required
 *   RFT_CASES    cases file, one case per line:
 *                name|folder-uri|message-uid|action|flags
 *                message-uid "file:/path.eml" appends that message to the
 *                folder first (used for the saved reply draft)
 *                flags: comma list of "browser", "send", "manual"
 *   RFT_MODULE   module to load if none is installed in the module dir
 */
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include <shell/e-shell.h>
#include <shell/e-shell-window.h>
#include <shell/e-shell-view.h>
#include <mail/e-mail-reader.h>
#include <mail/e-mail-paned-view.h>
#include <mail/e-mail-browser.h>
#include <mail/e-mail-display.h>
#include <mail/message-list.h>
#include <composer/e-msg-composer.h>
#include <composer/e-composer-from-header.h>
#include <libemail-engine/libemail-engine.h>
#include <libedataserver/libedataserver.h>

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Generous limits: the first folder open in a fresh profile is slow. */
#define WAIT_LONG_MS   60000
#define WAIT_MS        20000
#define SETTLE_MS      1500

void gtk_module_init (gint *argc, gchar ***argv);

static FILE *result_fp;
static EMsgComposer *last_composer;
static CamelMimeMessage *last_message;
static EMailBrowser *last_browser;

/**
 * wait_for:
 * @cond: condition to poll
 * @data: argument for @cond
 * @timeout_ms: give up after this many milliseconds
 *
 * Runs the main loop until @cond returns %TRUE. A nested loop is fine
 * here: the driver is the only one waiting.
 *
 * Returns: %TRUE if the condition was met in time.
 */
static gboolean
wait_for (gboolean (*cond) (gpointer),
	  gpointer data,
	  guint timeout_ms)
{
	gint64 end = g_get_monotonic_time () + (gint64) timeout_ms * 1000;

	while (!cond (data)) {
		if (g_get_monotonic_time () > end)
			return FALSE;
		while (g_main_context_iteration (NULL, FALSE))
			;
		g_usleep (10000);
	}
	return TRUE;
}

static gboolean
never (gpointer data)
{
	(void) data;
	return FALSE;
}

/**
 * settle:
 * @ms: time to keep the main loop running
 *
 * Lets pending idle handlers (action updates, async loads) run.
 */
static void
settle (guint ms)
{
	wait_for (never, NULL, ms);
}

/**
 * emit:
 * @builder: a finished JSON object builder
 *
 * Writes the object as one line to the result file.
 */
static void
emit (JsonBuilder *builder)
{
	g_autoptr (JsonGenerator) gen = json_generator_new ();
	g_autoptr (JsonNode) root = json_builder_get_root (builder);
	g_autofree gchar *text = NULL;

	json_generator_set_root (gen, root);
	text = json_generator_to_data (gen, NULL);
	fprintf (result_fp, "%s\n", text);
	fflush (result_fp);
}

/**
 * screenshot:
 * @name: file name stem
 *
 * Saves the virtual screen as $RFT_RESULT-<name>.png for debugging.
 */
static void
screenshot (const gchar *name)
{
	GdkWindow *root = gdk_get_default_root_window ();
	g_autoptr (GdkPixbuf) pix = gdk_pixbuf_get_from_window (root, 0, 0,
		gdk_window_get_width (root), gdk_window_get_height (root));
	g_autofree gchar *path = g_strdup_printf ("%s-%s.png", g_getenv ("RFT_RESULT"), name);

	if (pix)
		gdk_pixbuf_save (pix, path, "png", NULL, NULL);
}

static void
emit_error (const gchar *name,
	    const gchar *message)
{
	screenshot (name);

	g_autoptr (JsonBuilder) b = json_builder_new ();

	json_builder_begin_object (b);
	json_builder_set_member_name (b, "case");
	json_builder_add_string_value (b, name);
	json_builder_set_member_name (b, "error");
	json_builder_add_string_value (b, message);
	json_builder_end_object (b);
	emit (b);
}

static void
composer_created_after_cb (EMailReader *reader,
			   EMsgComposer *composer,
			   CamelMimeMessage *message,
			   gpointer user_data)
{
	(void) reader;
	(void) user_data;

	g_set_object (&last_composer, composer);
	g_set_object (&last_message, message);
}

static void
window_added_cb (GtkApplication *app,
		 GtkWindow *window,
		 gpointer user_data)
{
	(void) app;
	(void) user_data;

	if (E_IS_MAIL_BROWSER (window)) {
		last_browser = E_MAIL_BROWSER (window);
		/* After the module's own handler, which was connected when the
		 * browser's extensions were loaded during construction. */
		g_signal_connect_after (window, "composer-created",
			G_CALLBACK (composer_created_after_cb), NULL);
	}
}

/**
 * find_paned_view:
 * @widget: root of a widget tree
 *
 * Returns: (transfer none) (nullable): the first EMailPanedView below @widget.
 */
static GtkWidget *
find_paned_view (GtkWidget *widget)
{
	GtkWidget *found = NULL;
	GList *children, *l;

	if (E_IS_MAIL_PANED_VIEW (widget))
		return widget;
	if (!GTK_IS_CONTAINER (widget))
		return NULL;

	children = gtk_container_get_children (GTK_CONTAINER (widget));
	for (l = children; l && !found; l = l->next)
		found = find_paned_view (l->data);
	g_list_free (children);

	return found;
}

typedef struct {
	EMailReader *reader;
	const gchar *uid;
	const gchar *action;
} ReaderWait;

static gboolean
message_loaded (gpointer data)
{
	ReaderWait *w = data;
	EMailDisplay *display = e_mail_reader_get_mail_display (w->reader);
	EMailPartList *parts = display ? e_mail_display_get_part_list (display) : NULL;
	const gchar *uid = parts ? e_mail_part_list_get_message_uid (parts) : NULL;

	return uid && g_str_equal (uid, w->uid);
}

static gboolean
action_sensitive (gpointer data)
{
	ReaderWait *w = data;
	GtkAction *action = e_mail_reader_get_action (w->reader, w->action);

	gboolean sensitive;

	/* Evolution 3.52 still uses GtkAction (replaced by EUIAction in 3.56). */
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	sensitive = action && gtk_action_is_sensitive (action);
	G_GNUC_END_IGNORE_DEPRECATIONS

	return sensitive;
}

static gboolean
list_has_uid (gpointer data)
{
	ReaderWait *w = data;
	MessageList *ml = MESSAGE_LIST (e_mail_reader_get_message_list (w->reader));

	return message_list_count (ml) > 0 && message_list_contains_uid (ml, w->uid);
}

static gboolean
composer_present (gpointer data)
{
	(void) data;
	return last_composer != NULL;
}

static gboolean
browser_present (gpointer data)
{
	(void) data;
	return last_browser != NULL;
}

static gboolean
pointer_cleared (gpointer data)
{
	return *(gpointer *) data == NULL;
}

/**
 * resolve_uid:
 * @folder: the folder
 * @wanted: message UID in the real folder
 *
 * Search folders prefix UIDs with a hash of the source folder; find the
 * one that ends in @wanted.
 *
 * Returns: (transfer full) (nullable): the UID to select in @folder.
 */
static gchar *
resolve_uid (CamelFolder *folder,
	     const gchar *wanted)
{
	GPtrArray *uids = camel_folder_get_uids (folder);
	gchar *found = NULL;

	for (guint i = 0; uids && i < uids->len && !found; i++)
		if (g_str_has_suffix (uids->pdata[i], wanted))
			found = g_strdup (uids->pdata[i]);
	if (uids)
		camel_folder_free_uids (folder, uids);

	return found;
}

/**
 * record_composer:
 * @name: case name
 * @composer: the composer to inspect
 *
 * Writes the sender-related state of @composer, plus the global
 * composer-show-from-override setting.
 */
static void
record_composer (const gchar *name,
		 EMsgComposer *composer)
{
	EComposerHeaderTable *table = e_msg_composer_get_header_table (composer);
	EComposerFromHeader *from = E_COMPOSER_FROM_HEADER (
		e_composer_header_table_get_header (table, E_COMPOSER_HEADER_FROM));
	EContentEditor *editor = e_html_editor_get_content_editor (e_msg_composer_get_editor (composer));
	g_autoptr (GSettings) settings = g_settings_new ("org.gnome.evolution.mail");
	g_autofree gchar *identity = e_composer_header_table_dup_identity_uid (table, NULL, NULL);
	g_autoptr (JsonBuilder) b = json_builder_new ();

	json_builder_begin_object (b);
	json_builder_set_member_name (b, "case");
	json_builder_add_string_value (b, name);
	json_builder_set_member_name (b, "override_visible");
	json_builder_add_boolean_value (b, e_composer_from_header_get_override_visible (from));
	json_builder_set_member_name (b, "override_address");
	json_builder_add_string_value (b, e_composer_from_header_get_address (from));
	json_builder_set_member_name (b, "override_name");
	json_builder_add_string_value (b, e_composer_from_header_get_name (from));
	json_builder_set_member_name (b, "identity");
	json_builder_add_string_value (b, identity);
	json_builder_set_member_name (b, "editor_changed");
	json_builder_add_boolean_value (b, e_content_editor_get_changed (editor));
	json_builder_set_member_name (b, "global_show_override");
	json_builder_add_boolean_value (b, g_settings_get_boolean (settings, "composer-show-from-override"));
	json_builder_end_object (b);
	emit (b);
}

/**
 * run_case:
 * @shell: the shell
 * @paned: the main window's mail reader
 * @line: one line of the cases file
 *
 * Selects the message, triggers the action and records the composer.
 */
static void
run_case (EShell *shell,
	  EMailReader *paned,
	  const gchar *line)
{
	g_auto (GStrv) f = g_strsplit (line, "|", 5);
	g_autoptr (CamelFolder) folder = NULL;
	g_autoptr (GError) error = NULL;
	g_autofree gchar *uid = NULL;
	EMailSession *session;
	EMailReader *reader = paned;
	ReaderWait w = { 0 };
	const gchar *name, *flags;
	gboolean browser, send, manual;

	if (g_strv_length (f) < 5)
		return;
	name = f[0];
	flags = f[4];
	browser = strstr (flags, "browser") != NULL;
	send = strstr (flags, "send") != NULL;
	manual = strstr (flags, "manual") != NULL;

	session = e_mail_backend_get_session (E_MAIL_BACKEND (
		e_shell_get_backend_by_name (shell, "mail")));
	folder = e_mail_session_uri_to_folder_sync (session, f[1], 0, NULL, &error);
	if (!folder) {
		emit_error (name, error ? error->message : "folder not found");
		return;
	}
	camel_folder_refresh_info_sync (folder, NULL, NULL);

	if (g_str_has_prefix (f[2], "file:")) {
		g_autoptr (CamelMimeMessage) msg = camel_mime_message_new ();
		g_autoptr (CamelStream) stream = camel_stream_fs_new_with_name (f[2] + 5, O_RDONLY, 0, &error);

		if (!stream || !camel_data_wrapper_construct_from_stream_sync (
				CAMEL_DATA_WRAPPER (msg), stream, NULL, &error) ||
		    !camel_folder_append_message_sync (folder, msg, NULL, &uid, NULL, &error)) {
			emit_error (name, error ? error->message : "cannot append message");
			return;
		}
	} else {
		uid = resolve_uid (folder, f[2]);
	}
	if (!uid) {
		GPtrArray *all = camel_folder_get_uids (folder);
		GString *msg = g_string_new (NULL);

		g_string_append_printf (msg, "message not found in folder '%s' (%d messages); uids:",
			camel_folder_get_full_name (folder), camel_folder_get_message_count (folder));

		for (guint i = 0; all && i < all->len; i++)
			g_string_append_printf (msg, " %s", (const gchar *) all->pdata[i]);
		if (all)
			camel_folder_free_uids (folder, all);
		emit_error (name, msg->str);
		g_string_free (msg, TRUE);
		return;
	}

	e_mail_reader_set_folder (paned, folder);
	w.reader = paned;
	w.uid = uid;
	if (!wait_for (list_has_uid, &w, WAIT_LONG_MS)) {
		emit_error (name, "message list did not load");
		return;
	}
	e_mail_reader_set_message (paned, uid);
	if (!wait_for (message_loaded, &w, WAIT_LONG_MS)) {
		emit_error (name, "message did not load");
		return;
	}

	if (browser) {
		last_browser = NULL;
		e_mail_reader_open_selected_mail (paned);
		if (!wait_for (browser_present, NULL, WAIT_MS)) {
			emit_error (name, "browser window did not open");
			return;
		}
		reader = E_MAIL_READER (last_browser);
		w.reader = reader;
		if (!wait_for (message_loaded, &w, WAIT_LONG_MS)) {
			emit_error (name, "message did not load in browser");
			return;
		}
	}

	w.action = f[3];
	settle (SETTLE_MS);
	if (!wait_for (action_sensitive, &w, WAIT_MS)) {
		emit_error (name, "action not available");
		return;
	}

	g_clear_object (&last_composer);
	g_clear_object (&last_message);
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	gtk_action_activate (e_mail_reader_get_action (reader, f[3]));
	G_GNUC_END_IGNORE_DEPRECATIONS
	if (!wait_for (composer_present, NULL, WAIT_LONG_MS)) {
		emit_error (name, "no composer-created signal");
		return;
	}
	/* Let the composer finish showing; a late re-binding of the From
	 * header would show up here. */
	settle (SETTLE_MS);

	if (manual) {
		/* A hand edit followed by another composer-created emission must
		 * survive: the module acts once per composer. */
		EComposerHeaderTable *table = e_msg_composer_get_header_table (last_composer);
		EComposerFromHeader *from = E_COMPOSER_FROM_HEADER (
			e_composer_header_table_get_header (table, E_COMPOSER_HEADER_FROM));
		e_composer_from_header_set_address (from, "manual@example.org");
		e_mail_reader_composer_created (reader, last_composer, last_message);
		settle (200);
	}

	record_composer (name, last_composer);

	if (send) {
		gpointer watch = last_composer;

		g_object_add_weak_pointer (G_OBJECT (last_composer), &watch);
		g_clear_object (&last_composer);
		e_msg_composer_send (E_MSG_COMPOSER (watch));
		if (!wait_for (pointer_cleared, &watch, WAIT_LONG_MS)) {
			emit_error (name, "composer not closed after send");
			gtk_widget_destroy (GTK_WIDGET (watch));
		}
	} else {
		gtk_widget_destroy (GTK_WIDGET (last_composer));
		g_clear_object (&last_composer);
	}

	if (browser && last_browser) {
		gtk_widget_destroy (GTK_WIDGET (last_browser));
		last_browser = NULL;
	}
	settle (300);
}

typedef struct {
	EShell *shell;
	GtkWidget *paned;
	GtkWidget *content;
} StartWait;

static gboolean
mail_view_ready (gpointer data)
{
	StartWait *s = data;
	GList *l;

	for (l = gtk_application_get_windows (GTK_APPLICATION (s->shell)); l; l = l->next) {
		EShellView *view;

		if (!E_IS_SHELL_WINDOW (l->data))
			continue;
		e_shell_window_set_active_view (l->data, "mail");
		view = e_shell_window_peek_shell_view (l->data, "mail");
		if (view) {
			s->content = GTK_WIDGET (e_shell_view_get_shell_content (view));
			s->paned = find_paned_view (s->content);
		}
		if (s->paned)
			return TRUE;
	}
	return FALSE;
}

/**
 * run_all:
 * @data: unused
 *
 * Waits for the mail view, runs every case and exits Evolution.
 *
 * Returns: %G_SOURCE_REMOVE
 */
static gboolean
run_all (gpointer data)
{
	StartWait s = { 0 };
	g_autofree gchar *cases = NULL;
	g_auto (GStrv) lines = NULL;

	(void) data;

	s.shell = e_shell_get_default ();
	if (!s.shell || !wait_for (mail_view_ready, &s, WAIT_LONG_MS)) {
		emit_error ("startup", "mail view did not appear");
		exit (2);
	}
	g_signal_connect (s.shell, "window-added", G_CALLBACK (window_added_cb), NULL);
	g_signal_connect_after (s.paned, "composer-created", G_CALLBACK (composer_created_after_cb), NULL);
	/* The main window's actions emit on the shell content, not the paned view. */
	if (E_IS_MAIL_READER (s.content))
		g_signal_connect_after (s.content, "composer-created", G_CALLBACK (composer_created_after_cb), NULL);
	settle (3000);

	if (!g_file_get_contents (g_getenv ("RFT_CASES"), &cases, NULL, NULL)) {
		emit_error ("startup", "cannot read RFT_CASES");
		exit (2);
	}
	lines = g_strsplit (cases, "\n", -1);
	for (gchar **l = lines; *l; l++)
		if (**l && **l != '#')
			run_case (s.shell, E_MAIL_READER (s.paned), *l);

	fprintf (result_fp, "{\"case\":\"done\"}\n");
	fclose (result_fp);
	/* A clean shell quit may ask questions (outbox, unsaved state);
	 * the isolated profile is thrown away anyway. */
	exit (0);
}

/**
 * load_module_if_not_installed:
 *
 * Uses an installed module if Evolution finds one (system module dir or the
 * user's module dir), otherwise the freshly built one, so the suite runs
 * both before and after "cmake --install". Loading two copies would
 * register the same types twice.
 *
 * The test runs with its own HOME, so a copy in the real user's module dir
 * is not seen; only the system dir and the test HOME are searched.
 */
static void
load_module_if_not_installed (void)
{
	const gchar *module = g_getenv ("RFT_MODULE");
	GPtrArray *dirs = e_util_get_directory_variants (EVOLUTION_MODULEDIR, EVOLUTION_PREFIX, TRUE);

	for (guint i = 0; dirs && i < dirs->len; i++) {
		g_autofree gchar *installed = g_build_filename (dirs->pdata[i], "module-reply-from-to.so", NULL);

		if (g_file_test (installed, G_FILE_TEST_EXISTS)) {
			fprintf (result_fp, "{\"case\":\"module\",\"path\":\"%s\"}\n", installed);
			g_ptr_array_unref (dirs);
			return;
		}
	}
	if (dirs)
		g_ptr_array_unref (dirs);

	if (module && e_module_load_file (module)) {
		fprintf (result_fp, "{\"case\":\"module\",\"path\":\"%s\"}\n", module);
		return;
	}
	fprintf (result_fp, "{\"case\":\"module\",\"error\":\"not loaded\"}\n");
}

/**
 * gtk_module_init:
 * @argc: unused
 * @argv: unused
 *
 * GTK module entry point. Only acts inside the evolution binary; helper
 * processes inherit GTK_MODULES too.
 */
G_MODULE_EXPORT void
gtk_module_init (gint *argc,
		 gchar ***argv)
{
	const gchar *out = g_getenv ("RFT_RESULT");

	(void) argc;
	(void) argv;

	if (g_strcmp0 (g_get_prgname (), "evolution") != 0 || !out)
		return;

	result_fp = fopen (out, "w");
	if (!result_fp)
		return;

	load_module_if_not_installed ();
	fflush (result_fp);
	g_timeout_add_seconds (1, run_all, NULL);
}
