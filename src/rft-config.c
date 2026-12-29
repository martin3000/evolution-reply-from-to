/*
 * evolution-reply-from-to: per-account settings in a key file.
 *
 * File: $XDG_CONFIG_HOME/evolution/reply-from-to.ini, one group per mail
 * account UID:
 *
 *   [1234567890.1234.5@host]
 *   Enabled=true
 *   Domains=example.org;example.net;
 *
 * A missing Domains key means "use the domain of the account address".
 * The settings live outside the ESource because a custom ESource extension
 * would also need a module inside evolution-data-server.
 */
#include "rft-config.h"

#include <errno.h>
#include <libedataserver/libedataserver.h>

#define RFT_CONFIG_FILE    "reply-from-to.ini"
#define RFT_KEY_ENABLED    "Enabled"
#define RFT_KEY_DOMAINS    "Domains"

/**
 * rft_config_path:
 *
 * Returns: (transfer full): the absolute path of the settings file.
 */
gchar *
rft_config_path (void)
{
	return g_build_filename (e_get_user_config_dir (), RFT_CONFIG_FILE, NULL);
}

/**
 * rft_config_load:
 * @account_uid: UID of the mail account (the CamelStore UID)
 * @out_domains: (out) (transfer full) (nullable): configured domains, or
 *   %NULL if the account uses the default (domain of its own address)
 *
 * Reads the file on every call, so changes from the account editor apply
 * to the next reply without a restart.
 *
 * Returns: %TRUE if the feature is enabled for the account.
 */
gboolean
rft_config_load (const gchar *account_uid,
		 gchar ***out_domains)
{
	g_autoptr (GKeyFile) kf = g_key_file_new ();
	g_autofree gchar *path = rft_config_path ();
	gboolean enabled;

	if (out_domains)
		*out_domains = NULL;

	if (!account_uid || !g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, NULL))
		return FALSE;

	/* A missing or malformed value reads as FALSE: off is the default. */
	enabled = g_key_file_get_boolean (kf, account_uid, RFT_KEY_ENABLED, NULL);

	if (out_domains && g_key_file_has_key (kf, account_uid, RFT_KEY_DOMAINS, NULL))
		*out_domains = g_key_file_get_string_list (kf, account_uid, RFT_KEY_DOMAINS, NULL, NULL);

	return enabled;
}

/**
 * rft_config_save:
 * @account_uid: UID of the mail account
 * @enabled: whether to use the "To:" address when replying
 * @domains: (nullable): domains to accept; %NULL or empty removes the key,
 *   which selects the default (domain of the account address)
 * @error: return location for a #GError
 *
 * Updates the group of one account and keeps all other groups unchanged.
 *
 * Returns: %TRUE on success.
 */
gboolean
rft_config_save (const gchar *account_uid,
		 gboolean enabled,
		 const gchar * const *domains,
		 GError **error)
{
	g_autoptr (GKeyFile) kf = g_key_file_new ();
	g_autofree gchar *path = rft_config_path ();
	g_autofree gchar *dir = g_path_get_dirname (path);

	g_return_val_if_fail (account_uid && *account_uid, FALSE);

	/* A missing file is fine; any other read error is ignored as well,
	 * because the file only ever contains what this module wrote. */
	g_key_file_load_from_file (kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);

	g_key_file_set_boolean (kf, account_uid, RFT_KEY_ENABLED, enabled);
	if (domains && *domains)
		g_key_file_set_string_list (kf, account_uid, RFT_KEY_DOMAINS,
			domains, g_strv_length ((gchar **) domains));
	else
		g_key_file_remove_key (kf, account_uid, RFT_KEY_DOMAINS, NULL);

	if (g_mkdir_with_parents (dir, 0700) != 0) {
		g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno),
			"Cannot create %s", dir);
		return FALSE;
	}

	return g_key_file_save_to_file (kf, path, error);
}
