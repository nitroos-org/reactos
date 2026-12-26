#!/bin/bash
# txn-mutation-check.sh TREE WORKDIR -- break the transaction core in known ways; the host transaction tests must notice each one.
set -u
T=${1:?tree}; W=${2:?work}; H=$(cd "$(dirname "$0")" && pwd); A=$H/..; N=$T/base/system/nitro-update
mkdir -p "$W"; live=0; dead=0
run() { # NAME PYTHON-EDIT
  rm -rf "$W/t"; mkdir -p "$W/t"; cp -r "$N" "$W/t/nu"; cp "$N/nu_txn.c" "$W/t/orig.c"
  python3 - "$W/t/nu/nu_txn.c" "$2" <<'PY'
import sys
p, edit = sys.argv[1], sys.argv[2]
a, b = edit.split("=>>")
s = open(p).read()
assert a in s, "pattern not found: " + a
open(p, "w").write(s.replace(a, b, 1))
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
run plan-size-not-checked '    if (body.n > NU_TXN_MAX_META - 4096)=>>    if (0)'
run file-size-cap-removed '        if (m->f[i].size > NU_TXN_MAX_FILE ||=>>        if (0 &&'
run space-check-fails-open '    {
        free(body.p);
        note(res, "(free space unknown)");
        return NU_E_NOSPACE;
    }=>>    {
        avail = ~(uint64_t)0;
    }'
echo "mutations killed $dead, survived $live"
