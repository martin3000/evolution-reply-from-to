/*
 * evolution-reply-from-to: account lookups shared by reply hook and page.
 */
#include "rft-account.h"
#include "rft-config.h"
#include "rft-pick.h"

/**
 * rft_account_default_domain:
 * @registry: the source registry
 * @account: a mail account source (has the Mail Account extension)
 *
 * Follows the account to its identity and returns the domain of the
 * identity's address, which is the default domain list of an account.
 *
 * Returns: (transfer full) (nullable): the lowercased domain, or %NULL.
 */
gchar *
rft_account_default_domain (ESourceRegistry *registry,
			    ESource *account)
{
	ESourceMailAccount *ext;
	g_autoptr (ESource) identity = NULL;
	g_autofree gchar *identity_uid = NULL;
	g_autofree gchar *address = NULL;

	if (!registry || !account || !e_source_has_extension (account, E_SOURCE_EXTENSION_MAIL_ACCOUNT))
		return NULL;

	ext = e_source_get_extension (account, E_SOURCE_EXTENSION_MAIL_ACCOUNT);
	identity_uid = e_source_mail_account_dup_identity_uid (ext);
	if (!identity_uid)
		return NULL;

	identity = e_source_registry_ref_source (registry, identity_uid);
	if (!identity || !e_source_has_extension (identity, E_SOURCE_EXTENSION_MAIL_IDENTITY))
		return NULL;

	address = e_source_mail_identity_dup_address (
		e_source_get_extension (identity, E_SOURCE_EXTENSION_MAIL_IDENTITY));

	return rft_address_domain (address);
}

/**
 * rft_account_effective_domains:
 * @registry: the source registry
 * @account_uid: UID of the mail account
 * @out_enabled: (out): whether the feature is enabled for the account
 *
 * Combines the stored settings with the default domain.
 *
 * Returns: (transfer full): the domains to accept, possibly empty.
 */
gchar **
rft_account_effective_domains (ESourceRegistry *registry,
			       const gchar *account_uid,
			       gboolean *out_enabled)
{
	g_auto (GStrv) stored = NULL;
	g_autoptr (ESource) account = NULL;
	g_autofree gchar *fallback = NULL;
	gchar **result;

	*out_enabled = rft_config_load (account_uid, &stored);

	if (stored) {
		/* Normalize again: the file may have been edited by hand. */
		g_autofree gchar *joined = g_strjoinv (";", stored);
		result = rft_parse_domain_list (joined);
		if (*result)
			return result;
		g_strfreev (result);
	}

	account = e_source_registry_ref_source (registry, account_uid);
	fallback = rft_account_default_domain (registry, account);
	result = g_new0 (gchar *, 2);
	result[0] = g_steal_pointer (&fallback);

	return result;
}
