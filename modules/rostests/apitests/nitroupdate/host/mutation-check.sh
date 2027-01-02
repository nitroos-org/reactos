#!/bin/bash
# mutation-check.sh TREE WORKDIR VECTOR_DIR...  -- breaks one rule at a time in a copy of the core and requires the vectors to notice.
# Prints "KILLED name (n mismatches)" or "SURVIVED name". Exit 1 if any mutation survives, does not apply or does not build.
# VECTOR_DIR is a vector directory or a packed .nuv file. Every mutation is killed by testdata/nitro-update-test-vectors.nuv together with
# testdata/nitro-update-test-vectors-large.nuv.gz (unpack it first) and testdata/nitro-update-spec.nuv; with the first pack alone some survive.
T=$(readlink -f "${1:?tree}"); W=$(readlink -f "${2:?work}"); shift 2; VDIRS="$*"; surv=0
N=$T/base/system/nitro-update; A=$T/modules/rostests/apitests/nitroupdate
mut() { # name file sed-expr   (file is looked up in the core directory, then in the test directory)
  local f
  rm -rf "$W/t"; mkdir -p "$W/t/base/system" "$W/t/modules/rostests/apitests"
  ln -s "$T/dll" "$W/t/dll"; ln -s "$T/sdk" "$W/t/sdk"; ln -s "$T/boot" "$W/t/boot"      # the build checks components.inf
  cp -r "$N" "$W/t/base/system/nitro-update"; cp -r "$A" "$W/t/modules/rostests/apitests/nitroupdate"
  f=$W/t/base/system/nitro-update/$2; [ -f "$f" ] || f=$W/t/modules/rostests/apitests/nitroupdate/$2
  cp "$f" "$W/orig.c"; sed -i "$3" "$f"
  if cmp -s "$W/orig.c" "$f"; then echo "NOCHANGE $1 (the mutation did not apply)"; surv=1; return; fi
  bash "$W/t/modules/rostests/apitests/nitroupdate/host/build.sh" "$W/t" "$W/mo" >/dev/null 2>&1 || { echo "BUILDFAIL $1"; surv=1; return; }
  local bad=0 d
  for d in $VDIRS; do bad=$((bad + $("$W/mo/nu_host_vectors" "$d" | grep -c ^MISMATCH))); done
  if [ $bad -gt 0 ]; then echo "KILLED $1 ($bad mismatches)"; else echo "SURVIVED $1"; surv=1; fi
}
mut key-size-not-enforced nu_verify.c 's/return NU_E_ROOT_KEYSIZE;$/continue;/'
mut root-expiry-ignored nu_verify.c 's/if (cur->expires <= now)/if (0)/'
mut channel-expiry-ignored nu_verify.c 's/if (exp <= now)/if (0)/'
mut signature-always-valid nu_crypto.c 's/return diff == 0;/return 1;/'
mut threshold-ignored nu_verify.c 's/return n >= ro->threshold;/return n >= 1;/'
mut stale-channel-ignored nu_verify.c 's/if (cseq < fseq)/if (0)/'
mut revoked-ignored nu_verify.c 's/rev->items\[i\].num == rseq/0/'
mut duplicate-json-keys-allowed nu_json.c 's/if (!strcmp(sorted\[i - 1\], sorted\[i\]))/if (0)/'
mut dest-check-off nu_verify.c 's/rc = nu_dest_check(dest);/rc = 0;/'
mut inflate-unbounded nu_verify.c 's/if (total > f->size)/if (0)/'
mut blob-hash-unchecked nu_verify.c 's/if (memcmp(digest, f->blob_sha256, 32))/if (0)/'
mut file-hash-unchecked nu_verify.c 's/if (memcmp(digest, f->sha256, 32))/if (0)/'
mut boot-critical-class-ignored nu_plan.c 's/if (f->boot_critical ||/if (0 ||/'
mut builtin-boot-names-ignored nu_plan.c 's/ || nu_dest_is_boot_critical_builtin(f->dest)//'
mut clock-future-ignored nu_verify.c 's/if (sa > now + 86400)/if (0)/'
mut root-chain-signature-unchecked nu_verify.c 's/if (!need_sigs(src, path, b, bl, cur, \&cur->root))/if (0)/'
mut release-hash-unchecked nu_verify.c 's/if ((int64_t)rbl != lsize || strcmp(hex, lsha))/if (0)/'
mut size-cap-off nu_vecrun.c 's/if (f->len > maxlen)/if (0)/'
mut engine-dir-allowed nu_verify.c 's/else if (ncomp == 1 \&\& first_sys/else if (0 \&\& first_sys/'
mut reserved-name-space-not-stripped nu_verify.c 's/while (base > 0 \&\& c\[base - 1\] == . .)/while (0)/'
mut release-fetch-not-bounded-by-signed-size nu_verify.c 's/(size_t)lsize, \&rb, \&rbl)/NU_MAX_META_RELEASE, \&rb, \&rbl)/'
mut declared-release-size-not-checked nu_verify.c 's/if (lsize < 1 || lsize > (int64_t)NU_MAX_META_RELEASE)/if (0)/'
mut root-chain-limit-silent nu_verify.c 's/if (steps++ >= NU_MAX_ROOT_STEPS)/if (steps++ >= 100000)/'
mut dir-allow-list-off nu_plan.c 's/if (nu_dest_dir_check(f->dest))/if (0)/'
mut dir-depth-ignored nu_plan.c 's/if (below <= r->max_below)/if (1)/'
mut drivers-row-widened nu_plan.c 's/{ "system32\/drivers", 1 }/{ "system32\/drivers", 2 }/'
mut spool-row-widened nu_plan.c 's/{ "system32\/spool\/drivers\/color", 1 }/{ "system32\/spool", 3 }/'
mut powershell-modules-row-widened nu_plan.c 's/windowspowershell\/v1.0\/modules", 3 }/windowspowershell\/v1.0\/modules", 8 }/'
mut powershell-parent-row nu_plan.c 's/{ "system32\/windowspowershell\/v1.0\/modules", 3 }/{ "system32\/windowspowershell", 8 }/'
mut config-allow-list-off nu_verify.c 's/!nu_dest_config_allowed(dest) || //'
mut sysnative-allowed nu_verify.c 's/if (!ci_eq_n(c, n, "sysnative"))/if (0)/'
mut spec-any-value-accepted nu_verify.c 's/return get_int(o, "spec", \&v) \&\& v == 1;/return 1;/'
mut spec-missing-accepted nu_verify.c 's/return get_int(o, "spec", \&v) \&\& v == 1;/return !get_int(o, "spec", \&v) || v == 1;/'
mut root-spec-unchecked nu_verify.c '/^static int root_parse/,/^}/s/if (!spec_ok(j))/if (0)/'
mut channel-spec-unchecked nu_verify.c 's/if (!spec_ok(c))/if (0)/'
mut release-spec-unchecked nu_verify.c '/^int nu_release_parse/,/^}/s/if (!spec_ok(j))/if (0)/'
exit $surv
