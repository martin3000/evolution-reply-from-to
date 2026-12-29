/*
 * evolution-reply-from-to: set the sender of a plain "Reply" from the
 * "To:" address of the original message.
 *
 * Listens to "composer-created", which Evolution emits after the reply
 * composer has been filled, on every mail reader:
 *  - EMailShellContent: the main window. Its actions run with the shell
 *    content as reader, so the signal is emitted there and not on the
 *    EMailPanedView inside it. The type is private to module-mail, so the
 *    extension attaches to the public base EShellContent and checks for
 *    the EMailReader interface.
 *  - EMailPanedView: kept for other embeddings of the paned view.
 *  - EMailBrowser: a message opened in its own window.
 */
#include "rft-reply.h"
#include "rft-account.h"
#include "rft-pick.h"

#include <mail/e-mail-browser.h>
#include <mail/e-mail-paned-view.h>
#include <mail/e-mail-reader.h>
#include <composer/e-msg-composer.h>
#include <composer/e-composer-from-header.h>
#include <libemail-engine/libemail-engine.h>
#include <shell/e-shell.h>
#include <shell/e-shell-content.h>

/* Marks a composer that was already handled; the address is set once only. */
#define RFT_DONE_KEY "rft-reply-from-to-done"

typedef struct { EExtension parent; } RftPaned;
typedef struct { EExtensionClass parent_class; } RftPanedClass;
typedef struct { EExtension parent; } RftBrowser;
typedef struct { EExtensionClass parent_class; } RftBrowserClass;
typedef struct { EExtension parent; } RftContent;
typedef struct { EExtensionClass parent_class; } RftContentClass;

GType rft_paned_get_type (void);
GType rft_browser_get_type (void);
GType rft_content_get_type (void);

G_DEFINE_DYNAMIC_TYPE (RftPaned, rft_paned, E_TYPE_EXTENSION)
G_DEFINE_DYNAMIC_TYPE (RftBrowser, rft_browser, E_TYPE_EXTENSION)
G_DEFINE_DYNAMIC_TYPE (RftContent, rft_content, E_TYPE_EXTENSION)

/**
 * is_plain_reply:
 * @composer: a freshly created composer
 *
 * "Reply" sets ANSWERED in X-Evolution-Source-Flags; "Reply to All" and
 * "Reply to List" add ANSWERED_ALL. Forward, redirect, new messages and
 * re-edited drafts never mark the composer as reply-or-forward with
 * ANSWERED alone.
 *
 * Returns: %TRUE for a plain "Reply".
 */
static gboolean
is_plain_reply (EMsgComposer *composer)
{
	const gchar *flags;
	g_auto (GStrv) tokens = NULL;

	if (!e_msg_composer_get_is_reply_or_forward (composer))
		return FALSE;

	flags = e_msg_composer_get_header (composer, "X-Evolution-Source-Flags", 0);
	if (!flags)
		return FALSE;

	tokens = g_strsplit_set (flags, " \t", -1);
	return g_strv_contains ((const gchar * const *) tokens, "ANSWERED") &&
	       !g_strv_contains ((const gchar * const *) tokens, "ANSWERED_ALL");
}

/**
 * dup_source_account_uid:
 * @composer: the reply composer
 * @message: the original message
 * @registry: the source registry
 *
 * Resolves X-Evolution-Source-Folder (the folder holding the original
 * message; search folders are already resolved to the real folder) to the
 * UID of its CamelStore, which is the UID of the mail account.
 *
 * POP accounts download into "On This Computer", so the folder's store is
 * the local one. Evolution then records the fetching account in the
 * message's X-Evolution-Source header; that account is used instead.
 *
 * Returns: (transfer full) (nullable): the account UID.
 */
static gchar *
dup_source_account_uid (EMsgComposer *composer,
			CamelMimeMessage *message,
			ESourceRegistry *registry)
{
	const gchar *uri, *fetched_by;
	g_autoptr (CamelSession) session = NULL;
	g_autoptr (ESource) fetch_account = NULL;
	CamelStore *store = NULL;
	gchar *uid;

	uri = e_msg_composer_get_header (composer, "X-Evolution-Source-Folder", 0);
	if (!uri)
		return NULL;

	session = e_msg_composer_ref_session (composer);
	if (!session || !e_mail_folder_uri_parse (session, uri, &store, NULL, NULL))
		return NULL;

	uid = g_strdup (camel_service_get_uid (CAMEL_SERVICE (store)));
	g_object_unref (store);

	if (g_strcmp0 (uid, E_MAIL_SESSION_LOCAL_UID) != 0)
		return uid;

	fetched_by = camel_mime_message_get_source (message);
	if (fetched_by && *fetched_by)
		fetch_account = e_source_registry_ref_source (registry, fetched_by);
	/* Only trust the header if it names an existing mail account. */
	if (fetch_account && e_source_has_extension (fetch_account, E_SOURCE_EXTENSION_MAIL_ACCOUNT)) {
		g_free (uid);
		uid = g_strdup (fetched_by);
	}

	return uid;
}

/**
 * apply_from_override:
 * @composer: the reply composer
 * @address: the address to send from
 *
 * Shows the "From:" override for this composer only and fills it with
 * @address and the display name Evolution chose (account or alias name).
 * The identity, and with it the transport, stays as Evolution selected it.
 */
static void
apply_from_override (EMsgComposer *composer,
		     const gchar *address)
{
	EComposerHeaderTable *table;
	EComposerFromHeader *from_header;
	EContentEditor *cnt_editor;
	g_autoptr (CamelInternetAddress) current = NULL;
	const gchar *name = NULL;

	/* With the override visible, Evolution takes the name from the
	 * override's name entry too; left empty, the mail would go out
	 * without a display name. */
	current = e_msg_composer_get_from (composer);
	if (current)
		camel_internet_address_get (current, 0, &name, NULL);

	table = e_msg_composer_get_header_table (composer);
	from_header = E_COMPOSER_FROM_HEADER (
		e_composer_header_table_get_header (table, E_COMPOSER_HEADER_FROM));

	/* "override-visible" is bound both ways to the global setting
	 * composer-show-from-override. Unbinding first keeps that setting
	 * unchanged for all other composers. */
	g_settings_unbind (from_header, "override-visible");

	e_composer_from_header_set_name (from_header, name ? name : "");
	e_composer_from_header_set_address (from_header, address);
	e_composer_from_header_set_override_visible (from_header, TRUE);

	/* Filling the fields counts as a user edit; without this, closing the
	 * untouched reply would ask to save a draft. */
	cnt_editor = e_html_editor_get_content_editor (e_msg_composer_get_editor (composer));
	e_content_editor_set_changed (cnt_editor, FALSE);
}

/**
 * composer_created_cb:
 * @reader: the mail reader the reply came from
 * @composer: the new composer
 * @message: (nullable): the original message
 * @user_data: unused
 *
 * Decides whether this composer is a plain reply in an enabled account
 * and, if a "To:" address matches the account's domains, uses it as sender.
 */
static void
composer_created_cb (EMailReader *reader,
		     EMsgComposer *composer,
		     CamelMimeMessage *message,
		     gpointer user_data)
{
	g_autofree gchar *account_uid = NULL;
	g_autofree gchar *address = NULL;
	g_auto (GStrv) domains = NULL;
	g_autoptr (CamelInternetAddress) current = NULL;
	const gchar *current_address = NULL;
	ESourceRegistry *registry;
	gboolean enabled = FALSE;

	(void) reader;
	(void) user_data;

	if (!message || g_object_get_data (G_OBJECT (composer), RFT_DONE_KEY))
		return;
	g_object_set_data (G_OBJECT (composer), RFT_DONE_KEY, GINT_TO_POINTER (1));

	if (!is_plain_reply (composer)) {
		g_debug ("not a plain reply, nothing to do");
		return;
	}

	registry = e_shell_get_registry (e_msg_composer_get_shell (composer));
	account_uid = dup_source_account_uid (composer, message, registry);
	if (!account_uid) {
		g_debug ("source account unknown, nothing to do");
		return;
	}

	domains = rft_account_effective_domains (registry, account_uid, &enabled);
	if (!enabled) {
		g_debug ("account %s not enabled", account_uid);
		return;
	}

	address = rft_pick_from_address (
		camel_mime_message_get_recipients (message, CAMEL_RECIPIENT_TYPE_TO),
		(const gchar * const *) domains);
	if (!address) {
		g_debug ("account %s: no To address in a configured domain", account_uid);
		return;
	}

	/* Evolution may already have chosen this address (account address or
	 * a matching alias); then the override would only add noise. */
	current = e_msg_composer_get_from (composer);
	if (current && camel_internet_address_get (current, 0, NULL, &current_address) &&
	    current_address && g_ascii_strcasecmp (current_address, address) == 0) {
		g_debug ("account %s: identity already uses %s", account_uid, address);
		return;
	}

	g_debug ("account %s: reply from %s", account_uid, address);
	apply_from_override (composer, address);
}

/**
 * extension_constructed:
 * @object: the extension instance
 *
 * Connects the handler to the extended mail reader.
 */
static void
extension_constructed (GObject *object)
{
	EExtensible *extensible = e_extension_get_extensible (E_EXTENSION (object));

	/* Shell content of calendar, contacts etc. is no mail reader. */
	if (E_IS_MAIL_READER (extensible))
		g_signal_connect (extensible, "composer-created",
			G_CALLBACK (composer_created_cb), NULL);
}

static void
rft_paned_class_init (RftPanedClass *klass)
{
	G_OBJECT_CLASS (klass)->constructed = extension_constructed;
	E_EXTENSION_CLASS (klass)->extensible_type = E_TYPE_MAIL_PANED_VIEW;
}

static void
rft_browser_class_init (RftBrowserClass *klass)
{
	G_OBJECT_CLASS (klass)->constructed = extension_constructed;
	E_EXTENSION_CLASS (klass)->extensible_type = E_TYPE_MAIL_BROWSER;
}

static void
rft_content_class_init (RftContentClass *klass)
{
	G_OBJECT_CLASS (klass)->constructed = extension_constructed;
	E_EXTENSION_CLASS (klass)->extensible_type = E_TYPE_SHELL_CONTENT;
}

static void rft_content_class_finalize (RftContentClass *klass) { (void) klass; }
static void rft_content_init (RftContent *self) { (void) self; }
static void rft_paned_class_finalize (RftPanedClass *klass) { (void) klass; }
static void rft_browser_class_finalize (RftBrowserClass *klass) { (void) klass; }
static void rft_paned_init (RftPaned *self) { (void) self; }
static void rft_browser_init (RftBrowser *self) { (void) self; }

/**
 * rft_reply_register_types:
 * @module: the module being loaded
 *
 * Registers the reader extensions with the type system.
 */
void
rft_reply_register_types (GTypeModule *module)
{
	rft_content_register_type (module);
	rft_paned_register_type (module);
	rft_browser_register_type (module);
}
