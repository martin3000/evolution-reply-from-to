/*
 * evolution-reply-from-to: per-account settings in a key file.
 */
#ifndef RFT_CONFIG_H
#define RFT_CONFIG_H

#include <glib.h>

G_BEGIN_DECLS

gchar *		rft_config_path		(void);
gboolean	rft_config_load		(const gchar *account_uid,
					 gchar ***out_domains);
gboolean	rft_config_save		(const gchar *account_uid,
					 gboolean enabled,
					 const gchar * const *domains,
					 GError **error);

G_END_DECLS

#endif /* RFT_CONFIG_H */
