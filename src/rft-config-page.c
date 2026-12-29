/*
 * evolution-reply-from-to: page "Antwort-Absender" in the account editor.
 *
 * An EExtension on EMailConfigNotebook adds the page after Evolution's own
 * pages. The settings are written when the editor is confirmed with OK
 * (EMailConfigPage::commit_changes); Cancel discards them.
 */
#include "rft-config-page.h"
#include "rft-account.h"
#include "rft-config.h"
#include "rft-pick.h"

#include <gtk/gtk.h>
#include <mail/e-mail-config-notebook.h>
#include <mail/e-mail-config-page.h>
#include <mail/e-mail-config-composing-page.h>
#include <libemail-engine/libemail-engine.h>

/* Right after "Composing Messages" (550), before "Security" (600). */
#define RFT_PAGE_SORT_ORDER (E_MAIL_CONFIG_COMPOSING_PAGE_SORT_ORDER + 10)

/* ---- the page ---------------------------------------------------------- */

typedef struct {
	GtkScrolledWindow parent;
	gchar *account_uid;
	GtkWidget *enable_check;
	GtkWidget *domains_entry;
} RftConfigPage;

typedef struct { GtkScrolledWindowClass parent_class; } RftConfigPageClass;

GType rft_config_page_get_type (void);
static void rft_config_page_interface_init (EMailConfigPageInterface *iface);

G_DEFINE_DYNAMIC_TYPE_EXTENDED (RftConfigPage, rft_config_page, GTK_TYPE_SCROLLED_WINDOW, 0,
	G_IMPLEMENT_INTERFACE_DYNAMIC (E_TYPE_MAIL_CONFIG_PAGE, rft_config_page_interface_init))

/**
 * rft_config_page_commit_changes:
 * @page: the page
 * @source_queue: sources Evolution will write; unused, the settings live
 *   in their own file
 *
 * Saves switch and domain list for the edited account.
 */
static void
rft_config_page_commit_changes (EMailConfigPage *page,
				GQueue *source_queue)
{
	RftConfigPage *self = (RftConfigPage *) page;
	g_auto (GStrv) domains = NULL;
	g_autoptr (GError) error = NULL;

	(void) source_queue;

	domains = rft_parse_domain_list (gtk_entry_get_text (GTK_ENTRY (self->domains_entry)));
	if (!rft_config_save (self->account_uid,
			gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (self->enable_check)),
			(const gchar * const *) domains, &error))
		g_warning ("Cannot save settings: %s", error->message);
}

/**
 * rft_config_page_check_complete:
 * @page: the page
 *
 * The page never blocks saving: invalid domain entries are dropped.
 *
 * Returns: always %TRUE.
 */
static gboolean
rft_config_page_check_complete (EMailConfigPage *page)
{
	(void) page;
	return TRUE;
}

static void
rft_config_page_interface_init (EMailConfigPageInterface *iface)
{
	iface->title = "Antwort-Absender";
	iface->sort_order = RFT_PAGE_SORT_ORDER;
	iface->commit_changes = rft_config_page_commit_changes;
	iface->check_complete = rft_config_page_check_complete;
}

static void
rft_config_page_finalize (GObject *object)
{
	g_free (((RftConfigPage *) object)->account_uid);
	G_OBJECT_CLASS (rft_config_page_parent_class)->finalize (object);
}

static void
rft_config_page_class_init (RftConfigPageClass *klass)
{
	G_OBJECT_CLASS (klass)->finalize = rft_config_page_finalize;
}

static void rft_config_page_class_finalize (RftConfigPageClass *klass) { (void) klass; }
static void rft_config_page_init (RftConfigPage *self) { (void) self; }

/**
 * rft_config_page_new:
 * @registry: the source registry, to find the default domain
 * @account_uid: UID of the edited mail account
 * @account: the edited account source
 *
 * Builds the page and fills it from the stored settings.
 *
 * Returns: (transfer floating): the page widget.
 */
static GtkWidget *
rft_config_page_new (ESourceRegistry *registry,
		     const gchar *account_uid,
		     ESource *account)
{
	RftConfigPage *self = g_object_new (rft_config_page_get_type (), NULL);
	g_auto (GStrv) stored = NULL;
	g_autofree gchar *fallback = NULL;
	g_autofree gchar *placeholder = NULL;
	g_autofree gchar *joined = NULL;
	GtkWidget *grid, *label;
	gboolean enabled;

	self->account_uid = g_strdup (account_uid);
	enabled = rft_config_load (account_uid, &stored);
	fallback = rft_account_default_domain (registry, account);

	grid = gtk_grid_new ();
	g_object_set (grid, "margin", 12, "row-spacing", 6, "column-spacing", 6, NULL);

	label = gtk_label_new (NULL);
	gtk_label_set_markup (GTK_LABEL (label), "<b>Absender beim Antworten</b>");
	gtk_widget_set_halign (label, GTK_ALIGN_START);
	gtk_grid_attach (GTK_GRID (grid), label, 0, 0, 2, 1);

	self->enable_check = gtk_check_button_new_with_mnemonic (
		"Bei „_Antworten“ die Adresse aus „An:“ der Originalmail als Absender verwenden");
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (self->enable_check), enabled);
	gtk_widget_set_margin_start (self->enable_check, 12);
	gtk_grid_attach (GTK_GRID (grid), self->enable_check, 0, 1, 2, 1);

	label = gtk_label_new_with_mnemonic ("_Domains:");
	gtk_widget_set_margin_start (label, 12);
	gtk_widget_set_halign (label, GTK_ALIGN_END);
	gtk_grid_attach (GTK_GRID (grid), label, 0, 2, 1, 1);

	self->domains_entry = gtk_entry_new ();
	gtk_widget_set_hexpand (self->domains_entry, TRUE);
	gtk_label_set_mnemonic_widget (GTK_LABEL (label), self->domains_entry);
	if (stored) {
		joined = g_strjoinv (", ", stored);
		gtk_entry_set_text (GTK_ENTRY (self->domains_entry), joined);
	}
	placeholder = fallback ? g_strdup_printf ("leer = %s", fallback) : NULL;
	if (placeholder)
		gtk_entry_set_placeholder_text (GTK_ENTRY (self->domains_entry), placeholder);
	gtk_grid_attach (GTK_GRID (grid), self->domains_entry, 1, 2, 1, 1);

	label = gtk_label_new (
		"Mehrere Domains durch Komma trennen. Leer lassen, um die Domain der Kontoadresse "
		"zu verwenden. Unterdomains passen nicht automatisch.\n\n"
		"Gilt nur für „Antworten“, nicht für „Allen antworten“, „An Liste antworten“ "
		"oder Weiterleiten. Verwendet wird die erste Adresse aus „An:“ mit einer dieser "
		"Domains; ohne Treffer bleibt der Absender unverändert.");
	gtk_label_set_line_wrap (GTK_LABEL (label), TRUE);
	gtk_label_set_xalign (GTK_LABEL (label), 0.0);
	gtk_widget_set_margin_start (label, 12);
	gtk_style_context_add_class (gtk_widget_get_style_context (label), "dim-label");
	gtk_grid_attach (GTK_GRID (grid), label, 0, 3, 2, 1);

	/* The domain list only matters while the feature is on. */
	g_object_bind_property (self->enable_check, "active", self->domains_entry, "sensitive",
		G_BINDING_SYNC_CREATE);

	gtk_widget_show_all (grid);
	e_mail_config_page_set_content (E_MAIL_CONFIG_PAGE (self), grid);

	return GTK_WIDGET (self);
}

/* ---- the notebook extension ------------------------------------------- */

typedef struct { EExtension parent; } RftNotebookExt;
typedef struct { EExtensionClass parent_class; } RftNotebookExtClass;

GType rft_notebook_ext_get_type (void);

G_DEFINE_DYNAMIC_TYPE (RftNotebookExt, rft_notebook_ext, E_TYPE_EXTENSION)

/**
 * rft_notebook_ext_constructed:
 * @object: the extension
 *
 * Adds the page to account editors of mail accounts. Transport-only or
 * collection editors without a mail account get no page.
 */
static void
rft_notebook_ext_constructed (GObject *object)
{
	EMailConfigNotebook *notebook;
	ESource *original, *account;
	EMailSession *session;
	GtkWidget *page;

	G_OBJECT_CLASS (rft_notebook_ext_parent_class)->constructed (object);

	notebook = E_MAIL_CONFIG_NOTEBOOK (e_extension_get_extensible (E_EXTENSION (object)));
	original = e_mail_config_notebook_get_original_source (notebook);
	account = e_mail_config_notebook_get_account_source (notebook);
	session = e_mail_config_notebook_get_session (notebook);

	/* The editor works on a scratch copy with the same UID; prefer the
	 * original, which is what the CamelStore of the account reports. */
	if (!original)
		original = account;
	if (!original || !account || !e_source_has_extension (account, E_SOURCE_EXTENSION_MAIL_ACCOUNT))
		return;

	page = rft_config_page_new (e_mail_session_get_registry (session),
		e_source_get_uid (original), account);
	e_mail_config_notebook_add_page (notebook, E_MAIL_CONFIG_PAGE (page));
}

static void
rft_notebook_ext_class_init (RftNotebookExtClass *klass)
{
	G_OBJECT_CLASS (klass)->constructed = rft_notebook_ext_constructed;
	E_EXTENSION_CLASS (klass)->extensible_type = E_TYPE_MAIL_CONFIG_NOTEBOOK;
}

static void rft_notebook_ext_class_finalize (RftNotebookExtClass *klass) { (void) klass; }
static void rft_notebook_ext_init (RftNotebookExt *self) { (void) self; }

/**
 * rft_config_page_register_types:
 * @module: the module being loaded
 *
 * Registers the page and the notebook extension.
 */
void
rft_config_page_register_types (GTypeModule *module)
{
	rft_config_page_register_type (module);
	rft_notebook_ext_register_type (module);
}
