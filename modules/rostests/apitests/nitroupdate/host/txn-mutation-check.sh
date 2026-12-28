#!/bin/bash
# txn-mutation-check.sh TREE WORKDIR -- break the transaction core in known ways; the host transaction tests must notice each one.
set -u
T=${1:?tree}; W=${2:?work}; H=$(cd "$(dirname "$0")" && pwd); A=$H/..; N=$T/base/system/nitro-update
mkdir -p "$W"; live=0; dead=0
run() { # NAME PYTHON-EDIT   (ONLY=name runs just that one)
  [ -n "${ONLY:-}" ] && [ "$1" != "$ONLY" ] && return
  rm -rf "$W/t"; mkdir -p "$W/t"; cp -r "$N" "$W/t/nu"; cp "$N/nu_txn.c" "$W/t/orig.c"
  python3 - "$W/t/nu/nu_txn.c" "$2" <<'PY'
import sys
p, edit = sys.argv[1], sys.argv[2]
s = open(p).read()
for one in edit.split("\n@@@@\n"):
    a, b = one.split("=>>")
    assert a in s, "pattern not found: " + a
    s = s.replace(a, b, 1)
open(p, "w").write(s)
PY
  [ $? -eq 0 ] || { echo "ERROR $1"; return; }
  MB=$T/dll/3rdparty/mbedtls
  CF="-O1 -g -w -I$W/t/nu -I$A -I$N/mbedtls_config -I$T/sdk/include/reactos/libs -I$T/sdk/include/reactos/libs/mbedtls -DMBEDTLS_CONFIG_FILE=\"nu_mbedtls_config.h\""
  gcc $CF $A/host/nu_txn_host.c $A/nu_fakefs.c $N/nu_json.c $N/nu_crypto.c $N/nu_verify.c $N/nu_plan.c $W/t/nu/nu_txn.c $(for f in bignum rsa rsa_internal sha256 platform platform_util md md_wrap oid asn1parse; do echo $MB/$f.c; done) -lz -o "$W/t/bin" 2>"$W/t/err" || { echo "BUILD-FAIL $1"; head -3 "$W/t/err"; return; }
  if timeout 300 "$W/t/bin" quick >"$W/t/out" 2>&1; then echo "SURVIVED $1"; live=$((live+1)); else echo "killed   $1"; dead=$((dead+1)); fi
}
run no-flush-before-rename '    r = env->fs->write_new(env->fs->ctx, path, data, len);
    if (!r) r = env->fs->flush(env->fs->ctx, path);=>>    r = env->fs->write_new(env->fs->ctx, path, data, len);'
run no-readback-hash '    if (!ex || memcmp(h, expect, 32)) return NU_E_FILE_HASH;=>>'
run no-store-backup '        rc = store_put(env, data, len, f->o, &ds);
        free(data);=>>        rc = 0;
        free(data);'
run no-armed-record '    rc = jnl_rec(env, &j, "ARMED", m->nf);=>>    rc = 0;'
run no-plan-feasibility-check '        *outcome = FWD_NEEDRB;
        note(t->res, f->d);
        rc = NU_OK;
        goto out;
    }
    /* pass 2=>>        (void)0;
    }
    /* pass 2'
run rollback-restores-nothing '        rc = restore_file(t, &t->m->f[i], &pending, &ds);
        if (rc) { dset_free(&ds); return rc; }=>>        (void)restore_file;'
run metas-not-renamed '        r = env->fs->rename(env->fs->ctx, sp, meta_final[k]);=>>        r = 0;'
run abort-keeps-staged-files 'static void unstage_all(tx *t, dset *ds)
{=>>static void unstage_all(tx *t, dset *ds)
{
    return;'
run journal-chain-not-checked '        if (memcmp(hx, tab + 1, 64)) { damaged = 1; break; }=>>'
run busy-treated-as-done '        if (r == NU_FS_BUSY) { pending++; continue; }
        if (r == NU_FS_NOENT && !f->has_n) continue;=>>        if (r == NU_FS_BUSY) continue;
        if (r == NU_FS_NOENT && !f->has_n) continue;'
run gc-removes-everything '    if (keep) return 0;
    snprintf(p, sizeof(p), "%s/%s", g->dir, name);=>>    snprintf(p, sizeof(p), "%s/%s", g->dir, name);'
run race-not-detected '        if (memcmp(h, f->o, 32)) { rc = NU_E_RACE; note(res, f->d); free(data); break; }=>>'
run torn-journal-tail-accepted '        if (!nl) { damaged = 1; break; }=>>        if (!nl) { break; }'
# directory flushes: each site, and all of them
run no-directory-flush-anywhere '    r = env->fs->flush_dir(env->fs->ctx, dir);=>>    r = 0; (void)dir;'
run no-flush-of-staged-files-dirs '    if (!rc) rc = dset_flush(env, &ds);                 /* the staged files=>>    if (!rc) dset_free(&ds);                 /* the staged files'
run no-flush-of-store-dirs '    if (!rc) rc = dset_flush(env, &ds);                 /* the objects=>>    if (!rc) dset_free(&ds);                 /* the objects'
run no-flush-of-new-journal '    if (!j->nrec)                                       /* the first record=>>    if (0)                                       /* the first record'
run no-flush-of-destination-renames '    rc = dset_flush(env, &ds);
    if (!rc) rc = jnl_rec(env, t->j, "FILESDONE", t->m->nf);=>>    dset_free(&ds);
    if (!rc) rc = jnl_rec(env, t->j, "FILESDONE", t->m->nf);'
run no-flush-of-bookkeeping-renames '    if (!rc) rc = dset_flush(env, &ds);
    else dset_free(&ds);=>>    dset_free(&ds);'
run no-flush-of-rollback '    rc = dset_flush(t->env, &ds);                       /* every file is back=>>    dset_free(&ds); rc = 0;                       /* every file is back'
run no-flush-of-abort '    rc = dset_flush(t->env, &ds);                       /* the staged files are gone=>>    dset_free(&ds); rc = 0;                       /* the staged files are gone'
# the recovery rules
run no-filesdone-record '    if (!rc) rc = jnl_rec(env, t->j, "FILESDONE", t->m->nf);=>>    (void)0;'
run changed-after-rename-undoes-the-update '        if (!exs && ex && !(f->has_o && !memcmp(h, f->o, 32)))=>>        if (0)'
run removal-of-changed-file-not-rechecked '            if (f->has_o && memcmp(h, f->o, 32))
            {
                done[i] = 2;=>>            if (0)
            {
                done[i] = 2;'
run gc-fails-on-damaged-manifest '    if (rc) goto skip;                                  /* a manifest=>>    if (rc) goto out;                                  /* a manifest'
run record-keys-not-validated ' || c[1] || nu_dest_check(files->keys[i])) goto bad;=>> || c[1]) goto bad;'
run plan-size-not-checked '    if (body.n > NU_TXN_MAX_META - (JNL_MAX_AFTER_PLAN + 2) * JNL_BLOCK)=>>    if (0)'
run file-size-cap-removed '        if (m->f[i].size > NU_TXN_MAX_FILE ||=>>        if (0 &&'
run space-check-fails-open '    {
        free(body.p);
        note(res, "(free space unknown)");
        return NU_E_NOSPACE;
    }=>>    {
        avail = ~(uint64_t)0;
    }'
run no-flush-of-files-final-at-the-start '            dset_add_parent(&ds, f->d);                 /* final, but=>>            (void)0;                 /* final, but'
run journal-records-not-block-aligned '        size_t pad = used ? JNL_BLOCK - used : 0;=>>        size_t pad = 0;'
run foreign-staged-bookkeeping-renamed '        if (!meta_written(t->m->type, k))=>>        if (0)'
# two guards of the same thing: only both removed can show (each alone is equivalent)
run no-flush-of-files-final-at-the-start-nor-before-waiting '            dset_add_parent(&ds, f->d);                 /* final, but=>>            (void)0;                 /* final, but
@@@@
        rc = dset_flush(env, &ds);                      /* what was done so far=>>        rc = 0; dset_free(&ds);                      /* what was done so far'
run dir-trusted-missing-passes-in-all-places '        return NU_E_FS;                                  /* no answer about who can write=>>        return NU_OK;                                  /* no answer about who can write
@@@@
    if (!env->fs->dir_trusted)
        return NU_E_FS;
    rc = env->fs->dir_trusted(env->fs->ctx, NU_P_ENGINE);=>>    rc = NU_FS_OK;
@@@@
    if (!env->fs->flush_dir || !env->fs->dir_trusted || !env->fs->block_size=>>    if (!env->fs->flush_dir || !env->fs->block_size'
run rights-not-read '    if (!e->has_o)
        return NU_OK;
    if (!env->fs->get_sd || !env->fs->sd_valid)=>>    return NU_OK;
    if (!env->fs->get_sd || !env->fs->sd_valid)'
run rights-read-failure-ignored '    if (r || !hex_text_ok(buf) || !env->fs->sd_valid(env->fs->ctx, buf))=>>    if (r) { free(e->so); e->so = NULL; return NU_OK; }
    if (!hex_text_ok(buf) || !env->fs->sd_valid(env->fs->ctx, buf))'
run plan-rights-not-validated '    if (r || !hex_text_ok(buf) || !env->fs->sd_valid(env->fs->ctx, buf))=>>    if (r || !hex_text_ok(buf))'
run rights-not-given-back-to-a-made-file '            if (absent[i] && f->sn)  =>>            if (0)  '
run rights-not-given-back-by-restore '        if (!ex && f->so)  =>>        if (0)  '
run rights-set-after-the-rename-in-a-made-file '                r = env->fs->rename_sd(env->fs->ctx, sp, f->d, f->sn);=>>                { r = env->fs->rename(env->fs->ctx, sp, f->d); if (!r) r = env->fs->set_sd(env->fs->ctx, f->d, f->sn); }'
run rights-set-after-the-rename-in-restore '            r = env->fs->rename_sd(env->fs->ctx, sp, f->d, f->so);=>>            { r = env->fs->rename(env->fs->ctx, sp, f->d); if (!r) r = env->fs->set_sd(env->fs->ctx, f->d, f->so); }'
run no-rename-sd-method-check ' || !env->fs->rename_sd || !env->fs->sd_valid)=>> || !env->fs->sd_valid)'
run rights-not-carried-into-the-rollback-record '        if (e->so && f->has_n)=>>        if (0)'
run block-size-not-checked '        if (env->fs->block_size(env->fs->ctx, &bs) != NU_FS_OK || !bs || (JNL_BLOCK % bs))=>>        if (env->fs->block_size(env->fs->ctx, &bs) != NU_FS_OK)'
run block-size-larger-than-padding-passes ' || (JNL_BLOCK % bs))=>>)'
run recovery-does-not-check-directories '    rc = check_dirs(env, &m, res);
    if (rc) { mani_free(&m); return rc; }=>>'
run recovery-leaves-the-result-alone '    memset(res, 0, sizeof(*res));                       /* every path answers a whole result, also the ones that find nothing to do */=>>'
run engine-directory-not-judged-before-repair '    rc = env->fs->dir_trusted(env->fs->ctx, NU_P_ENGINE);
    if (rc != NU_FS_OK && rc != NU_FS_NOENT)=>>    rc = NU_FS_OK;
    if (rc != NU_FS_OK && rc != NU_FS_NOENT)'
run peek-repairs-the-journal '    rc = jnl_load_ex(env, &j, 0);
    if (rc)
        return rc;
    if (j.nrec && (!strcmp(j.lastkind, "ARMED")=>>    rc = jnl_load_ex(env, &j, 1);
    if (rc)
        return rc;
    if (j.nrec && (!strcmp(j.lastkind, "ARMED")'
run peek-ignores-filesdone '!strcmp(j.lastkind, "FILESDONE") || =>>'
run peek-ignores-rbstart ' || !strcmp(j.lastkind, "RBSTART")))
        *needed = 1;=>>))
        *needed = 1;'
run peek-wants-a-planned-journal '    if (j.nrec && (!strcmp(j.lastkind, "ARMED")=>>    if (j.nrec && (!strcmp(j.lastkind, "PLAN") || !strcmp(j.lastkind, "STAGED") || !strcmp(j.lastkind, "ARMED")'
run peek-says-work-on-a-damaged-journal '    rc = jnl_load_ex(env, &j, 0);
    if (rc)
        return rc;=>>    rc = jnl_load_ex(env, &j, 0);
    if (rc)
    {
        *needed = 1;
        return NU_OK;
    }'
run read-back-no-neither-state-rule '    if (!f->has_o && !f->has_n)
        return 0;=>>'
run read-back-boot-critical-allowed ' || nu_dest_is_boot_critical_builtin(f->d))
        return 0;=>>)
        return 0;'
run read-back-directory-rule-removed '    if (nu_dest_dir_check(f->d) || =>>    if ('
run read-back-config-rule-removed '        if (!nu_dest_config_allowed(f->d) || nu_dest_is_executable_ext(f->d))
            return 0;=>>'
run read-back-config-removal-allowed '        if (!f->has_n && strcmp(type, "rollback"))=>>        if (0)'
run read-back-rights-without-state '    if ((f->so && !f->has_o) || (f->sn && !f->has_n))
        return 0;=>>'
run read-back-duplicate-names '    if (!names_distinct(m))
        goto bad;=>>'
run read-back-names-case-sensitive '        if (cx >= '"'"'A'"'"' && cx <= '"'"'Z'"'"') cx += 32;
        if (cy >= '"'"'A'"'"' && cy <= '"'"'Z'"'"') cy += 32;=>>'
run recovery-rights-not-validated '    if (!env->fs->sd_valid || !rights_valid(env, &m)) { mani_free(&m); return NU_E_JOURNAL; }=>>'
run rollback-rights-not-validated '    if (!env->fs->sd_valid || !rights_valid(env, &last)) { mani_free(&last); return NU_E_STORE; }=>>'
run plan-takes-entries-recovery-refuses '        if (!entry_rules_ok(&m->f[i], m->type))
        {
            note(res, m->f[i].d);
            return NU_E_BAD_DEST;
        }=>>'
run plan-takes-duplicate-names '    if (!names_distinct(m))
        return NU_E_BAD_DEST;=>>'
echo "mutations killed $dead, survived $live"
