/*
 * evolution-reply-from-to: account lookups shared by reply hook and page.
 */
#ifndef RFT_ACCOUNT_H
#define RFT_ACCOUNT_H

#include <libedataserver/libedataserver.h>

G_BEGIN_DECLS

gchar *		rft_account_default_domain	(ESourceRegistry *registry,
						 ESource *account);
gchar **	rft_account_effective_domains	(ESourceRegistry *registry,
						 const gchar *account_uid,
						 gboolean *out_enabled);

G_END_DECLS

#endif /* RFT_ACCOUNT_H */
