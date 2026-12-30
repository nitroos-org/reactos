/*
 * RPC binding API
 *
 * Copyright 2001 Ove Kåven, TransGaming Technologies
 * Copyright 2003 Mike Hearn
 * Copyright 2004 Filip Navara
 * Copyright 2006 CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "winerror.h"
#include "winternl.h"

#include "rpc.h"
#include "rpcndr.h"

#include "wine/debug.h"

#include "rpc_binding.h"
#include "rpc_assoc.h"

WINE_DEFAULT_DEBUG_CHANNEL(rpc);

LPSTR RPCRT4_strdupWtoA(LPCWSTR src)
{
  DWORD len;
  LPSTR s;
  if (!src) return NULL;
  len = WideCharToMultiByte(CP_ACP, 0, src, -1, NULL, 0, NULL, NULL);
  s = malloc(len);
  WideCharToMultiByte(CP_ACP, 0, src, -1, s, len, NULL, NULL);
  return s;
}

LPWSTR RPCRT4_strdupAtoW(LPCSTR src)
{
  DWORD len;
  LPWSTR s;
  if (!src) return NULL;
  len = MultiByteToWideChar(CP_ACP, 0, src, -1, NULL, 0);
  s = malloc(len * sizeof(WCHAR));
  MultiByteToWideChar(CP_ACP, 0, src, -1, s, len);
  return s;
}

/* A copy of the SLEN characters of SRC (-1: up to its nul) that ends with a nul; *WLEN gets its length without the nul,
 * in characters */
static LPWSTR RPCRT4_strndupAtoW(LPCSTR src, INT slen, ULONG *wlen)
{
  DWORD len = 0;
  LPWSTR s;
  *wlen = 0;
  if (!src) return NULL;
  if (slen == -1) slen = strlen(src);
  if (slen) len = MultiByteToWideChar(CP_ACP, 0, src, slen, NULL, 0);
  s = malloc((len + 1) * sizeof(WCHAR));
  if (!s) return NULL;
  if (len) MultiByteToWideChar(CP_ACP, 0, src, slen, s, len);
  s[len] = 0;
  *wlen = len;
  return s;
}

LPWSTR RPCRT4_strndupW(LPCWSTR src, INT slen)
{
  DWORD len;
  LPWSTR s;
  if (!src) return NULL;
  if (slen == -1) slen = lstrlenW(src);
  len = slen;
  s = malloc((len + 1) * sizeof(WCHAR));
  if (!s) return NULL;
  memcpy(s, src, len*sizeof(WCHAR));
  s[len] = 0;
  return s;
}

/* Wipes and frees a copy of a password, or of a string that contains one. The whole block is wiped: the length that a
 * caller gave for its string need not be the size of the copy. */
void RPCRT4_FreeSecret(void *secret)
{
  if (!secret) return;
  SecureZeroMemory(secret, _msize(secret));
  free(secret);
}

/* Wipes and frees the copy of the password in IDENTITY (one of RpcAuthInfo_Create's copies) */
static void rpcrt4_wipe_password(SEC_WINNT_AUTH_IDENTITY_W *identity)
{
  RPCRT4_FreeSecret(identity->Password);
  identity->Password = NULL;
  identity->PasswordLength = 0;
}

static RPC_STATUS RPCRT4_AllocBinding(RpcBinding** Binding, BOOL server)
{
  RpcBinding* NewBinding;

  *Binding = NewBinding = calloc(1, sizeof(RpcBinding));
  if (!NewBinding) return RPC_S_OUT_OF_MEMORY;
  NewBinding->refs = 1;
  NewBinding->server = server;
  InitializeSRWLock(&NewBinding->resolve_lock);

  return RPC_S_OK;
}

static RPC_STATUS RPCRT4_CreateBindingA(RpcBinding** Binding, BOOL server, LPCSTR Protseq)
{
  RpcBinding* NewBinding;
  RPC_STATUS status;

  status = RPCRT4_AllocBinding(&NewBinding, server);
  if (status != RPC_S_OK) return status;
  NewBinding->Protseq = strdup(Protseq);

  TRACE("binding: %p\n", NewBinding);
  *Binding = NewBinding;

  return RPC_S_OK;
}

static RPC_STATUS RPCRT4_CreateBindingW(RpcBinding** Binding, BOOL server, LPCWSTR Protseq)
{
  RpcBinding* NewBinding;
  RPC_STATUS status;

  status = RPCRT4_AllocBinding(&NewBinding, server);
  if (status != RPC_S_OK) return status;
  NewBinding->Protseq = RPCRT4_strdupWtoA(Protseq);

  TRACE("binding: %p\n", NewBinding);
  *Binding = NewBinding;

  return RPC_S_OK;
}

static RPC_STATUS RPCRT4_CompleteBindingA(RpcBinding* Binding, LPCSTR NetworkAddr,
                                          LPCSTR Endpoint, LPCSTR NetworkOptions)
{
  RPC_STATUS status;

  TRACE("(RpcBinding == ^%p, NetworkAddr == %s, EndPoint == %s, NetworkOptions == %s)\n", Binding,
   debugstr_a(NetworkAddr), debugstr_a(Endpoint), debugstr_a(NetworkOptions));

  /* Either may be NULL. strdup is a compiler builtin whose argument must not be NULL,
   * so it is only called for a string; the test of Endpoint below relies on that. */
  free(Binding->NetworkAddr);
  Binding->NetworkAddr = NetworkAddr ? strdup(NetworkAddr) : NULL;
  free(Binding->Endpoint);
  Binding->Endpoint = Endpoint ? strdup(Endpoint) : NULL;
  free(Binding->NetworkOptions);
  Binding->NetworkOptions = RPCRT4_strdupAtoW(NetworkOptions);

  /* only attempt to get an association if the binding is complete */
  if (Endpoint && Endpoint[0] != '\0')
  {
    status = RPCRT4_GetAssociation(Binding->Protseq, Binding->NetworkAddr,
                                   Binding->Endpoint, Binding->NetworkOptions,
                                   &Binding->Assoc);
    if (status != RPC_S_OK)
        return status;
  }

  return RPC_S_OK;
}

static RPC_STATUS RPCRT4_CompleteBindingW(RpcBinding* Binding, LPCWSTR NetworkAddr,
                                          LPCWSTR Endpoint, LPCWSTR NetworkOptions)
{
  RPC_STATUS status;

  TRACE("(RpcBinding == ^%p, NetworkAddr == %s, EndPoint == %s, NetworkOptions == %s)\n", Binding, 
   debugstr_w(NetworkAddr), debugstr_w(Endpoint), debugstr_w(NetworkOptions));

  free(Binding->NetworkAddr);
  Binding->NetworkAddr = RPCRT4_strdupWtoA(NetworkAddr);
  free(Binding->Endpoint);
  Binding->Endpoint = RPCRT4_strdupWtoA(Endpoint);
  free(Binding->NetworkOptions);
  Binding->NetworkOptions = wcsdup(NetworkOptions);

  /* only attempt to get an association if the binding is complete */
  if (Endpoint && Endpoint[0] != '\0')
  {
    status = RPCRT4_GetAssociation(Binding->Protseq, Binding->NetworkAddr,
                                   Binding->Endpoint, Binding->NetworkOptions,
                                   &Binding->Assoc);
    if (status != RPC_S_OK)
        return status;
  }

  return RPC_S_OK;
}

/* TRUE: the binding has an endpoint, and its association with it */
BOOL RPCRT4_HasEndpoint(RpcBinding* Binding)
{
  BOOL ret;

  AcquireSRWLockShared(&Binding->resolve_lock);
  ret = Binding->Endpoint && Binding->Endpoint[0];
  ReleaseSRWLockShared(&Binding->resolve_lock);
  return ret;
}

/* Gives a binding without an endpoint this one and the association for it, both together. A binding that got one
 * meanwhile (from the first call of another thread) keeps it. */
RPC_STATUS RPCRT4_ResolveBinding(RpcBinding* Binding, LPCSTR Endpoint)
{
  RPC_STATUS status;
  RpcAssoc *assoc, *old_assoc;
  LPSTR endpoint, old_endpoint;

  TRACE("(RpcBinding == ^%p, EndPoint == \"%s\"\n", Binding, Endpoint);

  if (!(endpoint = strdup(Endpoint))) return RPC_S_OUT_OF_MEMORY;
  status = RPCRT4_GetAssociation(Binding->Protseq, Binding->NetworkAddr, endpoint, Binding->NetworkOptions, &assoc);
  if (status != RPC_S_OK)
  {
    free(endpoint);
    return status;
  }

  AcquireSRWLockExclusive(&Binding->resolve_lock);
  if (Binding->Endpoint && Binding->Endpoint[0])
  {
    old_endpoint = endpoint;
    old_assoc = assoc;
  }
  else
  {
    old_endpoint = Binding->Endpoint;
    old_assoc = Binding->Assoc;
    Binding->Endpoint = endpoint;
    Binding->Assoc = assoc;
  }
  ReleaseSRWLockExclusive(&Binding->resolve_lock);

  free(old_endpoint);
  if (old_assoc) RpcAssoc_Release(old_assoc);
  return RPC_S_OK;
}

RPC_STATUS RPCRT4_SetBindingObject(RpcBinding* Binding, const UUID* ObjectUuid)
{
  TRACE("(*RpcBinding == ^%p, UUID == %s)\n", Binding, debugstr_guid(ObjectUuid)); 
  if (ObjectUuid) Binding->ObjectUuid = *ObjectUuid;
  else UuidCreateNil(&Binding->ObjectUuid);
  return RPC_S_OK;
}

RPC_STATUS RPCRT4_MakeBinding(RpcBinding** Binding, RpcConnection* Connection)
{
  RpcBinding* NewBinding;
  RPC_STATUS status;
  TRACE("(RpcBinding == ^%p, Connection == ^%p)\n", Binding, Connection);

  status = RPCRT4_AllocBinding(&NewBinding, Connection->server);
  if (status != RPC_S_OK) return status;
  NewBinding->Protseq = strdup(rpcrt4_conn_get_name(Connection));
  NewBinding->NetworkAddr = strdup(Connection->NetworkAddr);
  NewBinding->Endpoint = strdup(Connection->Endpoint);
  NewBinding->FromConn = Connection;

  TRACE("binding: %p\n", NewBinding);
  *Binding = NewBinding;

  return RPC_S_OK;
}

void RPCRT4_AddRefBinding(RpcBinding* Binding)
{
  InterlockedIncrement(&Binding->refs);
}

RPC_STATUS RPCRT4_ReleaseBinding(RpcBinding* Binding)
{
  if (InterlockedDecrement(&Binding->refs))
    return RPC_S_OK;

  TRACE("binding: %p\n", Binding);
  if (Binding->Assoc) RpcAssoc_Release(Binding->Assoc);
  free(Binding->Endpoint);
  free(Binding->NetworkAddr);
  free(Binding->Protseq);
  free(Binding->NetworkOptions);
  free(Binding->CookieAuth);
  if (Binding->AuthInfo) RpcAuthInfo_Release(Binding->AuthInfo);
  if (Binding->QOS) RpcQualityOfService_Release(Binding->QOS);
  free(Binding);
  return RPC_S_OK;
}

/*
 * Delegation with explicit credentials. Windows (10.0.19045, measured with NTLM at every level from connect to
 * privacy, with the credentials of another account and with the caller's own account given explicitly) takes
 * the binding's authentication information, then fails every call on it: RPC_S_SEC_PKG_ERROR over ncacn_np and
 * ncacn_ip_tcp, ERROR_ACCESS_DENIED over ncalrpc; the server routine is not reached. With the process's default
 * credentials the same QOS is accepted. Windows refuses the default level too; here the default level is stored
 * as none, so such a binding does not reach this check. Other protocol sequences were not measured.
 */
static RPC_STATUS rpcrt4_check_delegate_identity(const RpcBinding *Binding)
{
  if (!Binding->AuthInfo || !Binding->AuthInfo->identity || !Binding->QOS ||
      Binding->AuthInfo->AuthnSvc != RPC_C_AUTHN_WINNT ||
      Binding->AuthInfo->AuthnLevel < RPC_C_AUTHN_LEVEL_CONNECT ||
      Binding->QOS->qos->ImpersonationType != RPC_C_IMP_LEVEL_DELEGATE)
    return RPC_S_OK;
  WARN("delegation with explicit credentials is refused\n");
  if (Binding->Protseq && !strcmp(Binding->Protseq, "ncalrpc"))
    return ERROR_ACCESS_DENIED;
  return RPC_S_SEC_PKG_ERROR;
}

RPC_STATUS RPCRT4_OpenBinding(RpcBinding* Binding, RpcConnection** Connection,
                              const RPC_SYNTAX_IDENTIFIER *TransferSyntax,
                              const RPC_SYNTAX_IDENTIFIER *InterfaceId, BOOL *from_cache)
{
  RPC_STATUS status;

  TRACE("(Binding == ^%p)\n", Binding);

  if (!Binding->server) {
     status = rpcrt4_check_delegate_identity(Binding);
     if (status != RPC_S_OK)
       return status;
     return RpcAssoc_GetClientConnection(Binding->Assoc, InterfaceId,
         TransferSyntax, Binding->AuthInfo, Binding->QOS, Binding->CookieAuth, Connection, from_cache);
  } else {
    /* we already have a connection with acceptable binding, so use it */
    if (Binding->FromConn) {
      *Connection = Binding->FromConn;
      return RPC_S_OK;
    } else {
       ERR("no connection in binding\n");
       return RPC_S_INTERNAL_ERROR;
    }
  }
}

RPC_STATUS RPCRT4_CloseBinding(RpcBinding* Binding, RpcConnection* Connection)
{
  TRACE("(Binding == ^%p)\n", Binding);
  if (!Connection) return RPC_S_OK;
  if (Binding->server) {
    /* don't destroy a connection that is cached in the binding */
    if (Binding->FromConn != Connection)
      RPCRT4_ReleaseConnection(Connection);
  }
  else {
    RpcAssoc_ReleaseIdleConnection(Binding->Assoc, Connection);
  }
  return RPC_S_OK;
}

static LPSTR RPCRT4_strconcatA(LPSTR dst, LPCSTR src)
{
  DWORD len = strlen(dst), slen = strlen(src);
  char *ndst = realloc(dst, len + slen + 2);
  if (!ndst)
  {
    free(dst);
    return NULL;
  }
  ndst[len] = ',';
  memcpy(ndst+len+1, src, slen+1);
  return ndst;
}

static LPWSTR RPCRT4_strconcatW(LPWSTR dst, LPCWSTR src)
{
  DWORD len = lstrlenW(dst), slen = lstrlenW(src);
  WCHAR *ndst = realloc(dst, (len + slen + 2) * sizeof(WCHAR));
  if (!ndst)
  {
    free(dst);
    return NULL;
  }
  ndst[len] = ',';
  memcpy(ndst+len+1, src, (slen+1)*sizeof(WCHAR));
  return ndst;
}

/* Copies the escaped version of a component into a string binding.
 * Note: doesn't nul-terminate the string */
static RPC_CSTR escape_string_binding_component(RPC_CSTR string_binding,
                                                const unsigned char *component)
{
  for (; *component; component++) {
    switch (*component) {
      case '@':
      case ':':
      case '[':
      case ']':
      case '\\':
        *string_binding++ = '\\';
        *string_binding++ = *component;
        break;
      default:
        *string_binding++ = *component;
        break;
    }
  }
  return string_binding;
}

static RPC_WSTR escape_string_binding_componentW(RPC_WSTR string_binding,
                                                 const WCHAR *component)
{
  for (; *component; component++) {
    switch (*component) {
      case '@':
      case ':':
      case '[':
      case ']':
      case '\\':
        *string_binding++ = '\\';
        *string_binding++ = *component;
        break;
      default:
        *string_binding++ = *component;
        break;
    }
  }
  return string_binding;
}

static const unsigned char *string_binding_find_delimiter(
    const unsigned char *string_binding, unsigned char delim)
{
  const unsigned char *next;
  for (next = string_binding; *next; next++) {
    if (*next == '\\') {
      next++;
      continue;
    }
    if (*next == delim)
      return next;
  }
  return NULL;
}

static const WCHAR *string_binding_find_delimiterW(
    const WCHAR *string_binding, WCHAR delim)
{
  const WCHAR *next;
  for (next = string_binding; *next; next++) {
    if (*next == '\\') {
      next++;
      continue;
    }
    if (*next == delim)
      return next;
  }
  return NULL;
}

static RPC_CSTR unescape_string_binding_component(
    const unsigned char *string_binding, int len)
{
  RPC_CSTR component, p;

  if (len == -1) len = strlen((const char *)string_binding);

  component = malloc((len + 1) * sizeof(*component));
  if (!component) return NULL;
  for (p = component; len > 0; string_binding++, len--) {
    if (*string_binding == '\\') {
      string_binding++;
      len--;
      *p++ = *string_binding;
    } else {
      *p++ = *string_binding;
    }
  }
  *p = '\0';
  return component;
}

static RPC_WSTR unescape_string_binding_componentW(
    const WCHAR *string_binding, int len)
{
  RPC_WSTR component, p;

  if (len == -1) len = lstrlenW(string_binding);

  component = malloc((len + 1) * sizeof(*component));
  if (!component) return NULL;
  for (p = component; len > 0; string_binding++, len--) {
    if (*string_binding == '\\') {
      string_binding++;
      len--;
      *p++ = *string_binding;
    } else {
      *p++ = *string_binding;
    }
  }
  *p = '\0';
  return component;
}

/***********************************************************************
 *             RpcStringBindingComposeA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcStringBindingComposeA(RPC_CSTR ObjUuid, RPC_CSTR Protseq,
                                           RPC_CSTR NetworkAddr, RPC_CSTR Endpoint,
                                           RPC_CSTR Options, RPC_CSTR *StringBinding )
{
  DWORD len = 1;
  RPC_CSTR data;

  TRACE( "(%s,%s,%s,%s,%s,%p)\n",
        debugstr_a( (char*)ObjUuid ), debugstr_a( (char*)Protseq ),
        debugstr_a( (char*)NetworkAddr ), debugstr_a( (char*)Endpoint ),
        debugstr_a( (char*)Options ), StringBinding );

  /* overestimate for each component for escaping of delimiters */
  if (ObjUuid && *ObjUuid) len += strlen((char*)ObjUuid) * 2 + 1;
  if (Protseq && *Protseq) len += strlen((char*)Protseq) * 2 + 1;
  if (NetworkAddr && *NetworkAddr) len += strlen((char*)NetworkAddr) * 2;
  if (Endpoint && *Endpoint) len += strlen((char*)Endpoint) * 2 + 2;
  if (Options && *Options) len += strlen((char*)Options) * 2 + 2;

  data = malloc(len);
  *StringBinding = data;

  if (ObjUuid && *ObjUuid) {
    data = escape_string_binding_component(data, ObjUuid);
    *data++ = '@';
  }
  if (Protseq && *Protseq) {
    data = escape_string_binding_component(data, Protseq);
    *data++ = ':';
  }
  if (NetworkAddr && *NetworkAddr)
    data = escape_string_binding_component(data, NetworkAddr);

  if ((Endpoint && *Endpoint) ||
      (Options && *Options)) {
    *data++ = '[';
    if (Endpoint && *Endpoint) {
      data = escape_string_binding_component(data, Endpoint);
      if (Options && *Options) *data++ = ',';
    }
    if (Options && *Options) {
      data = escape_string_binding_component(data, Options);
    }
    *data++ = ']';
  }
  *data = 0;

  return RPC_S_OK;
}

/***********************************************************************
 *             RpcStringBindingComposeW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcStringBindingComposeW( RPC_WSTR ObjUuid, RPC_WSTR Protseq,
                                            RPC_WSTR NetworkAddr, RPC_WSTR Endpoint,
                                            RPC_WSTR Options, RPC_WSTR* StringBinding )
{
  DWORD len = 1;
  RPC_WSTR data;

  TRACE("(%s,%s,%s,%s,%s,%p)\n",
       debugstr_w( ObjUuid ), debugstr_w( Protseq ),
       debugstr_w( NetworkAddr ), debugstr_w( Endpoint ),
       debugstr_w( Options ), StringBinding);

  /* overestimate for each component for escaping of delimiters */
  if (ObjUuid && *ObjUuid) len += lstrlenW(ObjUuid) * 2 + 1;
  if (Protseq && *Protseq) len += lstrlenW(Protseq) * 2 + 1;
  if (NetworkAddr && *NetworkAddr) len += lstrlenW(NetworkAddr) * 2;
  if (Endpoint && *Endpoint) len += lstrlenW(Endpoint) * 2 + 2;
  if (Options && *Options) len += lstrlenW(Options) * 2 + 2;

  data = malloc(len * sizeof(WCHAR));
  *StringBinding = data;

  if (ObjUuid && *ObjUuid) {
    data = escape_string_binding_componentW(data, ObjUuid);
    *data++ = '@';
  }
  if (Protseq && *Protseq) {
    data = escape_string_binding_componentW(data, Protseq);
    *data++ = ':';
  }
  if (NetworkAddr && *NetworkAddr) {
    data = escape_string_binding_componentW(data, NetworkAddr);
  }
  if ((Endpoint && *Endpoint) ||
      (Options && *Options)) {
    *data++ = '[';
    if (Endpoint && *Endpoint) {
      data = escape_string_binding_componentW(data, Endpoint);
      if (Options && *Options) *data++ = ',';
    }
    if (Options && *Options) {
      data = escape_string_binding_componentW(data, Options);
    }
    *data++ = ']';
  }
  *data = 0;

  return RPC_S_OK;
}


/***********************************************************************
 *             RpcStringBindingParseA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcStringBindingParseA( RPC_CSTR StringBinding, RPC_CSTR *ObjUuid,
                                          RPC_CSTR *Protseq, RPC_CSTR *NetworkAddr,
                                          RPC_CSTR *Endpoint, RPC_CSTR *Options)
{
  const unsigned char *data, *next;
  static const char ep_opt[] = "endpoint=";
  BOOL endpoint_already_found = FALSE;

  TRACE("(%s,%p,%p,%p,%p,%p)\n", debugstr_a((char*)StringBinding),
       ObjUuid, Protseq, NetworkAddr, Endpoint, Options);

  if (ObjUuid) *ObjUuid = NULL;
  if (Protseq) *Protseq = NULL;
  if (NetworkAddr) *NetworkAddr = NULL;
  if (Endpoint) *Endpoint = NULL;
  if (Options) *Options = NULL;

  data = StringBinding;

  next = string_binding_find_delimiter(data, '@');
  if (next) {
    UUID uuid;
    RPC_STATUS status;
    RPC_CSTR str_uuid = unescape_string_binding_component(data, next - data);
    status = UuidFromStringA(str_uuid, &uuid);
    if (status != RPC_S_OK) {
      free(str_uuid);
      return status;
    }
    if (ObjUuid)
      *ObjUuid = str_uuid;
    else
      free(str_uuid);
    data = next+1;
  }

  next = string_binding_find_delimiter(data, ':');
  if (next) {
    if (Protseq) *Protseq = unescape_string_binding_component(data, next - data);
    data = next+1;
  } else {
    goto fail;
  }

  next = string_binding_find_delimiter(data, '[');
  if (next) {
    const unsigned char *close;
    RPC_CSTR opt;

    if (NetworkAddr) *NetworkAddr = unescape_string_binding_component(data, next - data);
    data = next+1;
    close = string_binding_find_delimiter(data, ']');
    if (!close) goto fail;

    /* tokenize options */
    while (data < close) {
      next = string_binding_find_delimiter(data, ',');
      if (!next || next > close) next = close;
      /* FIXME: this is kind of inefficient */
      opt = unescape_string_binding_component(data, next - data);
      data = next+1;

      /* parse option */
      next = string_binding_find_delimiter(opt, '=');
      if (!next) {
        /* not an option, must be an endpoint */
        if (endpoint_already_found) goto fail;
        if (Endpoint) *Endpoint = opt;
        else free(opt);
        endpoint_already_found = TRUE;
      } else {
        if (strncmp((const char *)opt, ep_opt, strlen(ep_opt)) == 0) {
          /* endpoint option */
          if (endpoint_already_found) goto fail;
          if (Endpoint) *Endpoint = unescape_string_binding_component(next+1, -1);
          free(opt);
          endpoint_already_found = TRUE;
        } else {
          /* network option */
          if (Options) {
            if (*Options) {
              /* FIXME: this is kind of inefficient */
              *Options = (unsigned char*) RPCRT4_strconcatA( (char*)*Options, (char *)opt);
              free(opt);
            } else
              *Options = opt;
          } else
            free(opt);
        }
      }
    }

    data = close+1;
    if (*data) goto fail;
  }
  else if (NetworkAddr) 
    *NetworkAddr = unescape_string_binding_component(data, -1);

  return RPC_S_OK;

fail:
  if (ObjUuid) RpcStringFreeA(ObjUuid);
  if (Protseq) RpcStringFreeA(Protseq);
  if (NetworkAddr) RpcStringFreeA(NetworkAddr);
  if (Endpoint) RpcStringFreeA(Endpoint);
  if (Options) RpcStringFreeA(Options);
  return RPC_S_INVALID_STRING_BINDING;
}

/***********************************************************************
 *             RpcStringBindingParseW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcStringBindingParseW( RPC_WSTR StringBinding, RPC_WSTR *ObjUuid,
                                          RPC_WSTR *Protseq, RPC_WSTR *NetworkAddr,
                                          RPC_WSTR *Endpoint, RPC_WSTR *Options)
{
  const WCHAR *data, *next;
  BOOL endpoint_already_found = FALSE;

  TRACE("(%s,%p,%p,%p,%p,%p)\n", debugstr_w(StringBinding),
       ObjUuid, Protseq, NetworkAddr, Endpoint, Options);

  if (ObjUuid) *ObjUuid = NULL;
  if (Protseq) *Protseq = NULL;
  if (NetworkAddr) *NetworkAddr = NULL;
  if (Endpoint) *Endpoint = NULL;
  if (Options) *Options = NULL;

  data = StringBinding;

  next = string_binding_find_delimiterW(data, '@');
  if (next) {
    UUID uuid;
    RPC_STATUS status;
    RPC_WSTR str_uuid = unescape_string_binding_componentW(data, next - data);
    status = UuidFromStringW(str_uuid, &uuid);
    if (status != RPC_S_OK) {
      free(str_uuid);
      return status;
    }
    if (ObjUuid)
      *ObjUuid = str_uuid;
    else
      free(str_uuid);
    data = next+1;
  }

  next = string_binding_find_delimiterW(data, ':');
  if (next) {
    if (Protseq) *Protseq = unescape_string_binding_componentW(data, next - data);
    data = next+1;
  } else {
    goto fail;
  }

  next = string_binding_find_delimiterW(data, '[');
  if (next) {
    const WCHAR *close;
    RPC_WSTR opt;

    if (NetworkAddr) *NetworkAddr = unescape_string_binding_componentW(data, next - data);
    data = next+1;
    close = string_binding_find_delimiterW(data, ']');
    if (!close) goto fail;

    /* tokenize options */
    while (data < close) {
      next = string_binding_find_delimiterW(data, ',');
      if (!next || next > close) next = close;
      /* FIXME: this is kind of inefficient */
      opt = unescape_string_binding_componentW(data, next - data);
      data = next+1;

      /* parse option */
      next = string_binding_find_delimiterW(opt, '=');
      if (!next) {
        /* not an option, must be an endpoint */
        if (endpoint_already_found) goto fail;
        if (Endpoint) *Endpoint = opt;
        else free(opt);
        endpoint_already_found = TRUE;
      } else {
        if (wcsncmp(opt, L"endpoint=", lstrlenW(L"endpoint=")) == 0) {
          /* endpoint option */
          if (endpoint_already_found) goto fail;
          if (Endpoint) *Endpoint = unescape_string_binding_componentW(next+1, -1);
          free(opt);
          endpoint_already_found = TRUE;
        } else {
          /* network option */
          if (Options) {
            if (*Options) {
              /* FIXME: this is kind of inefficient */
              *Options = RPCRT4_strconcatW(*Options, opt);
              free(opt);
            } else
              *Options = opt;
          } else
            free(opt);
        }
      }
    }

    data = close+1;
    if (*data) goto fail;
  } else if (NetworkAddr) 
    *NetworkAddr = unescape_string_binding_componentW(data, -1);

  return RPC_S_OK;

fail:
  if (ObjUuid) RpcStringFreeW(ObjUuid);
  if (Protseq) RpcStringFreeW(Protseq);
  if (NetworkAddr) RpcStringFreeW(NetworkAddr);
  if (Endpoint) RpcStringFreeW(Endpoint);
  if (Options) RpcStringFreeW(Options);
  return RPC_S_INVALID_STRING_BINDING;
}

/***********************************************************************
 *             RpcBindingFree (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingFree( RPC_BINDING_HANDLE* Binding )
{
  RPC_STATUS status;
  TRACE("(%p) = %p\n", Binding, *Binding);
  if (*Binding)
    status = RPCRT4_ReleaseBinding(*Binding);
  else
    status = RPC_S_INVALID_BINDING;
  if (status == RPC_S_OK) *Binding = NULL;
  return status;
}
  
/***********************************************************************
 *             RpcBindingVectorFree (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingVectorFree( RPC_BINDING_VECTOR** BindingVector )
{
  ULONG c;

  TRACE("(%p)\n", BindingVector);
  for (c=0; c<(*BindingVector)->Count; c++) RpcBindingFree(&(*BindingVector)->BindingH[c]);
  free(*BindingVector);
  *BindingVector = NULL;
  return RPC_S_OK;
}
  
/***********************************************************************
 *             RpcBindingInqObject (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingInqObject( RPC_BINDING_HANDLE Binding, UUID* ObjectUuid )
{
  RpcBinding* bind = Binding;

  TRACE("(%p,%p) = %s\n", Binding, ObjectUuid, debugstr_guid(&bind->ObjectUuid));
  *ObjectUuid = bind->ObjectUuid;
  return RPC_S_OK;
}

/***********************************************************************
 *             RpcBindingSetObject (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingSetObject( RPC_BINDING_HANDLE Binding, UUID* ObjectUuid )
{
  RpcBinding* bind = Binding;

  TRACE("(%p,%s)\n", Binding, debugstr_guid(ObjectUuid));
  if (bind->server) return RPC_S_WRONG_KIND_OF_BINDING;
  return RPCRT4_SetBindingObject(Binding, ObjectUuid);
}

/***********************************************************************
 *             RpcBindingFromStringBindingA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingFromStringBindingA( RPC_CSTR StringBinding, RPC_BINDING_HANDLE* Binding )
{
  RPC_STATUS ret;
  RpcBinding* bind = NULL;
  RPC_CSTR ObjectUuid, Protseq, NetworkAddr, Endpoint, Options;
  UUID Uuid;

  TRACE("(%s,%p)\n", debugstr_a((char*)StringBinding), Binding);

  ret = RpcStringBindingParseA(StringBinding, &ObjectUuid, &Protseq,
                              &NetworkAddr, &Endpoint, &Options);
  if (ret != RPC_S_OK) return ret;

  ret = UuidFromStringA(ObjectUuid, &Uuid);

  if (ret == RPC_S_OK)
    ret = RPCRT4_CreateBindingA(&bind, FALSE, (char*)Protseq);
  if (ret == RPC_S_OK) {
      ret = RPCRT4_SetBindingObject(bind, &Uuid);
      if (ret == RPC_S_OK)
        ret = RPCRT4_CompleteBindingA(bind, (char*)NetworkAddr, (char*)Endpoint, (char*)Options);

      if (ret == RPC_S_OK)
        *Binding = (RPC_BINDING_HANDLE)bind;
      else
        RPCRT4_ReleaseBinding(bind);
  }

  RpcStringFreeA(&Options);
  RpcStringFreeA(&Endpoint);
  RpcStringFreeA(&NetworkAddr);
  RpcStringFreeA(&Protseq);
  RpcStringFreeA(&ObjectUuid);

  return ret;
}

/***********************************************************************
 *             RpcBindingFromStringBindingW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingFromStringBindingW( RPC_WSTR StringBinding, RPC_BINDING_HANDLE* Binding )
{
  RPC_STATUS ret;
  RpcBinding* bind = NULL;
  RPC_WSTR ObjectUuid, Protseq, NetworkAddr, Endpoint, Options;
  UUID Uuid;

  TRACE("(%s,%p)\n", debugstr_w(StringBinding), Binding);

  ret = RpcStringBindingParseW(StringBinding, &ObjectUuid, &Protseq,
                              &NetworkAddr, &Endpoint, &Options);
  if (ret != RPC_S_OK) return ret;

  ret = UuidFromStringW(ObjectUuid, &Uuid);

  if (ret == RPC_S_OK)
    ret = RPCRT4_CreateBindingW(&bind, FALSE, Protseq);
  if (ret == RPC_S_OK) {
      ret = RPCRT4_SetBindingObject(bind, &Uuid);
      if (ret == RPC_S_OK)
        ret = RPCRT4_CompleteBindingW(bind, NetworkAddr, Endpoint, Options);

      if (ret == RPC_S_OK)
        *Binding = (RPC_BINDING_HANDLE)bind;
      else
        RPCRT4_ReleaseBinding(bind);
  }

  RpcStringFreeW(&Options);
  RpcStringFreeW(&Endpoint);
  RpcStringFreeW(&NetworkAddr);
  RpcStringFreeW(&Protseq);
  RpcStringFreeW(&ObjectUuid);

  return ret;
}
  
/***********************************************************************
 *             RpcBindingToStringBindingA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingToStringBindingA( RPC_BINDING_HANDLE Binding, RPC_CSTR *StringBinding )
{
  RPC_STATUS ret;
  RpcBinding* bind = Binding;
  RPC_CSTR ObjectUuid;

  TRACE("(%p,%p)\n", Binding, StringBinding);

  if (UuidIsNil(&bind->ObjectUuid, &ret))
    ObjectUuid = NULL;
  else
  {
    ret = UuidToStringA(&bind->ObjectUuid, &ObjectUuid);
    if (ret != RPC_S_OK) return ret;
  }

  AcquireSRWLockShared(&bind->resolve_lock);
  ret = RpcStringBindingComposeA(ObjectUuid, (unsigned char*)bind->Protseq, (unsigned char*) bind->NetworkAddr,
                                 (unsigned char*) bind->Endpoint, NULL, StringBinding);
  ReleaseSRWLockShared(&bind->resolve_lock);

  RpcStringFreeA(&ObjectUuid);

  return ret;
}
  
/***********************************************************************
 *             RpcBindingToStringBindingW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingToStringBindingW( RPC_BINDING_HANDLE Binding, RPC_WSTR *StringBinding )
{
  RPC_STATUS ret;
  unsigned char *str = NULL;
  TRACE("(%p,%p)\n", Binding, StringBinding);
  ret = RpcBindingToStringBindingA(Binding, &str);
  *StringBinding = RPCRT4_strdupAtoW((char*)str);
  RpcStringFreeA(&str);
  return ret;
}

/***********************************************************************
 *             I_RpcBindingInqTransportType (RPCRT4.@)
 */
RPC_STATUS WINAPI I_RpcBindingInqTransportType( RPC_BINDING_HANDLE Binding, unsigned int * Type )
{

  FIXME( "(%p,%p): stub\n", Binding, Type);
  *Type = TRANSPORT_TYPE_LPC;
  return RPC_S_OK;
}

/***********************************************************************
 *             I_RpcBindingSetAsync (RPCRT4.@)
 * NOTES
 *  Exists in win9x and winNT, but with different number of arguments
 *  (9x version has 3 arguments, NT has 2).
 */
RPC_STATUS WINAPI I_RpcBindingSetAsync( RPC_BINDING_HANDLE Binding, RPC_BLOCKING_FN BlockingFn)
{
  RpcBinding* bind = Binding;

  TRACE( "(%p,%p): stub\n", Binding, BlockingFn );

  bind->BlockingFn = BlockingFn;

  return RPC_S_OK;
}

/***********************************************************************
 *             RpcBindingCopy (RPCRT4.@)
 */
RPC_STATUS RPC_ENTRY RpcBindingCopy(
  RPC_BINDING_HANDLE SourceBinding,
  RPC_BINDING_HANDLE* DestinationBinding)
{
  RpcBinding *DestBinding;
  RpcBinding *SrcBinding = SourceBinding;
  RPC_STATUS status;

  TRACE("(%p, %p)\n", SourceBinding, DestinationBinding);

  status = RPCRT4_AllocBinding(&DestBinding, SrcBinding->server);
  if (status != RPC_S_OK) return status;

  DestBinding->ObjectUuid = SrcBinding->ObjectUuid;
  DestBinding->BlockingFn = SrcBinding->BlockingFn;
  DestBinding->Protseq = strdup(SrcBinding->Protseq);
  DestBinding->NetworkAddr = strdup(SrcBinding->NetworkAddr);
  DestBinding->NetworkOptions = wcsdup(SrcBinding->NetworkOptions);
  DestBinding->CookieAuth = wcsdup(SrcBinding->CookieAuth);
  AcquireSRWLockShared(&SrcBinding->resolve_lock);
  DestBinding->Endpoint = strdup(SrcBinding->Endpoint);
  if (SrcBinding->Assoc) RpcAssoc_AddRef(SrcBinding->Assoc);
  DestBinding->Assoc = SrcBinding->Assoc;
  ReleaseSRWLockShared(&SrcBinding->resolve_lock);

  if (SrcBinding->AuthInfo) RpcAuthInfo_AddRef(SrcBinding->AuthInfo);
  DestBinding->AuthInfo = SrcBinding->AuthInfo;
  if (SrcBinding->QOS) RpcQualityOfService_AddRef(SrcBinding->QOS);
  DestBinding->QOS = SrcBinding->QOS;

  *DestinationBinding = DestBinding;
  return RPC_S_OK;
}

/***********************************************************************
 *             RpcBindingReset (RPCRT4.@)
 */
RPC_STATUS RPC_ENTRY RpcBindingReset(RPC_BINDING_HANDLE Binding)
{
    RpcBinding *bind = Binding;
    RpcAssoc *assoc;
    LPSTR endpoint;

    TRACE("(%p)\n", Binding);

    AcquireSRWLockExclusive(&bind->resolve_lock);
    endpoint = bind->Endpoint;
    assoc = bind->Assoc;
    bind->Endpoint = NULL;
    bind->Assoc = NULL;
    ReleaseSRWLockExclusive(&bind->resolve_lock);

    free(endpoint);
    if (assoc) RpcAssoc_Release(assoc);

    return RPC_S_OK;
}

/***********************************************************************
 *             RpcImpersonateClient (RPCRT4.@)
 *
 * Impersonates the client connected via a binding handle so that security
 * checks are done in the context of the client.
 *
 * PARAMS
 *  BindingHandle [I] Handle to the binding to the client.
 *
 * RETURNS
 *  Success: RPS_S_OK.
 *  Failure: RPC_STATUS value.
 *
 * NOTES
 *
 * If BindingHandle is NULL then the function impersonates the client
 * connected to the binding handle of the current thread.
 */
RPC_STATUS WINAPI RpcImpersonateClient(RPC_BINDING_HANDLE BindingHandle)
{
    RpcBinding *bind;

    TRACE("(%p)\n", BindingHandle);

    /* No handle and no call on this thread: RPC_S_NO_CALL_ACTIVE (measured on Windows 10.0.19045) */
    if (!BindingHandle) BindingHandle = I_RpcGetCurrentCallHandle();
    if (!BindingHandle) return RPC_S_NO_CALL_ACTIVE;

    bind = BindingHandle;
    if (bind->FromConn)
        return rpcrt4_conn_impersonate_client(bind->FromConn);
    return RPC_S_WRONG_KIND_OF_BINDING;
}

/***********************************************************************
 *             RpcRevertToSelfEx (RPCRT4.@)
 *
 * Stops impersonating the client connected to the binding handle so that security
 * checks are no longer done in the context of the client.
 *
 * PARAMS
 *  BindingHandle [I] Handle to the binding to the client.
 *
 * RETURNS
 *  Success: RPS_S_OK.
 *  Failure: RPC_STATUS value.
 *
 * NOTES
 *
 * If BindingHandle is NULL then the function stops impersonating the client
 * connected to the binding handle of the current thread.
 */
RPC_STATUS WINAPI RpcRevertToSelfEx(RPC_BINDING_HANDLE BindingHandle)
{
    RpcBinding *bind;

    TRACE("(%p)\n", BindingHandle);

    /* No handle and no call on this thread: RPC_S_NO_CALL_ACTIVE (measured on Windows 10.0.19045) */
    if (!BindingHandle) BindingHandle = I_RpcGetCurrentCallHandle();
    if (!BindingHandle) return RPC_S_NO_CALL_ACTIVE;

    bind = BindingHandle;
    if (bind->FromConn)
        return rpcrt4_conn_revert_to_self(bind->FromConn);
    return RPC_S_WRONG_KIND_OF_BINDING;
}

static inline BOOL has_nt_auth_identity(ULONG AuthnSvc)
{
    switch (AuthnSvc)
    {
    case RPC_C_AUTHN_GSS_NEGOTIATE:
    case RPC_C_AUTHN_WINNT:
    case RPC_C_AUTHN_GSS_KERBEROS:
        return TRUE;
    default:
        return FALSE;
    }
}

RPC_STATUS RpcAuthInfo_Create(ULONG AuthnLevel, ULONG AuthnSvc,
                              CredHandle cred, TimeStamp exp,
                              ULONG cbMaxToken,
                              RPC_AUTH_IDENTITY_HANDLE identity,
                              RpcAuthInfo **ret)
{
    RpcAuthInfo *AuthInfo = malloc(sizeof(*AuthInfo));
    if (!AuthInfo)
        return RPC_S_OUT_OF_MEMORY;

    AuthInfo->refs = 1;
    AuthInfo->AuthnLevel = AuthnLevel;
    AuthInfo->AuthnSvc = AuthnSvc;
    AuthInfo->cred = cred;
    AuthInfo->exp = exp;
    AuthInfo->cbMaxToken = cbMaxToken;
    AuthInfo->identity = identity;
    AuthInfo->server_principal_name = NULL;
    AuthInfo->lrpc_token = NULL;

    /* duplicate the SEC_WINNT_AUTH_IDENTITY structure, if applicable, to
     * enable better matching in RpcAuthInfo_IsEqual */
    if (identity && has_nt_auth_identity(AuthnSvc))
    {
        const SEC_WINNT_AUTH_IDENTITY_W *nt_identity = identity;
        AuthInfo->nt_identity = malloc(sizeof(*AuthInfo->nt_identity));
        if (!AuthInfo->nt_identity)
        {
            free(AuthInfo);
            return RPC_S_OUT_OF_MEMORY;
        }

        /* the copy is in Unicode, each string ends with a nul, and the lengths are its own in characters */
        AuthInfo->nt_identity->Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
        if (nt_identity->Flags & SEC_WINNT_AUTH_IDENTITY_UNICODE)
        {
            AuthInfo->nt_identity->User = RPCRT4_strndupW(nt_identity->User, nt_identity->UserLength);
            AuthInfo->nt_identity->UserLength = nt_identity->User ? nt_identity->UserLength : 0;
            AuthInfo->nt_identity->Domain = RPCRT4_strndupW(nt_identity->Domain, nt_identity->DomainLength);
            AuthInfo->nt_identity->DomainLength = nt_identity->Domain ? nt_identity->DomainLength : 0;
            AuthInfo->nt_identity->Password = RPCRT4_strndupW(nt_identity->Password, nt_identity->PasswordLength);
            AuthInfo->nt_identity->PasswordLength = nt_identity->Password ? nt_identity->PasswordLength : 0;
        }
        else
        {
            AuthInfo->nt_identity->User = RPCRT4_strndupAtoW((const char *)nt_identity->User, nt_identity->UserLength,
                                                             &AuthInfo->nt_identity->UserLength);
            AuthInfo->nt_identity->Domain = RPCRT4_strndupAtoW((const char *)nt_identity->Domain,
                                                               nt_identity->DomainLength,
                                                               &AuthInfo->nt_identity->DomainLength);
            AuthInfo->nt_identity->Password = RPCRT4_strndupAtoW((const char *)nt_identity->Password,
                                                                 nt_identity->PasswordLength,
                                                                 &AuthInfo->nt_identity->PasswordLength);
        }

        if ((nt_identity->User && !AuthInfo->nt_identity->User) ||
            (nt_identity->Domain && !AuthInfo->nt_identity->Domain) ||
            (nt_identity->Password && !AuthInfo->nt_identity->Password))
        {
            free(AuthInfo->nt_identity->User);
            free(AuthInfo->nt_identity->Domain);
            rpcrt4_wipe_password(AuthInfo->nt_identity);
            free(AuthInfo->nt_identity);
            free(AuthInfo);
            return RPC_S_OUT_OF_MEMORY;
        }
    }
    else
        AuthInfo->nt_identity = NULL;
    *ret = AuthInfo;
    return RPC_S_OK;
}

ULONG RpcAuthInfo_AddRef(RpcAuthInfo *AuthInfo)
{
    return InterlockedIncrement(&AuthInfo->refs);
}

ULONG RpcAuthInfo_Release(RpcAuthInfo *AuthInfo)
{
    ULONG refs = InterlockedDecrement(&AuthInfo->refs);

    if (!refs)
    {
        if (SecIsValidHandle(&AuthInfo->cred))
            FreeCredentialsHandle(&AuthInfo->cred);
        if (AuthInfo->lrpc_token)
            CloseHandle(AuthInfo->lrpc_token);
        if (AuthInfo->nt_identity)
        {
            free(AuthInfo->nt_identity->User);
            free(AuthInfo->nt_identity->Domain);
            rpcrt4_wipe_password(AuthInfo->nt_identity);
            free(AuthInfo->nt_identity);
        }
        free(AuthInfo->server_principal_name);
        free(AuthInfo);
    }

    return refs;
}

/* The identity of the token the calling thread acts with (its impersonation token, or else the token of the process): a
 * connection carries it (the pipe peer, the logon of the NTLM exchange), so it is only handed to a caller with the
 * same one. FALSE if the token cannot be read: such a caller gets a connection of its own.
 * The pseudo handle for the effective token (-6) is read, not a handle opened with OpenThreadToken: opening the
 * token of an impersonating thread copies it and makes the thread impersonate the copy. */
BOOL RPCRT4_GetCallerTokenKey(RpcTokenKey *key)
{
    HANDLE effective = (HANDLE)(LONG_PTR)-6;
    TOKEN_STATISTICS stats;
    DWORD size;

    memset(key, 0, sizeof(*key));
    if (!GetTokenInformation(effective, TokenStatistics, &stats, sizeof(stats), &size))
        return FALSE;
    key->auth_id = stats.AuthenticationId;
    key->modified_id = stats.ModifiedId;
    key->token_type = stats.TokenType;
    key->impersonation_level = stats.ImpersonationLevel;
    return TRUE;
}

BOOL RpcAuthInfo_IsEqual(const RpcAuthInfo *AuthInfo1, const RpcAuthInfo *AuthInfo2)
{
    if (AuthInfo1 == AuthInfo2)
        return TRUE;

    if (!AuthInfo1 || !AuthInfo2)
        return FALSE;

    if ((AuthInfo1->AuthnLevel != AuthInfo2->AuthnLevel) ||
        (AuthInfo1->AuthnSvc != AuthInfo2->AuthnSvc))
        return FALSE;

    /* the server the security context was set up for */
    if (!AuthInfo1->server_principal_name != !AuthInfo2->server_principal_name ||
        (AuthInfo1->server_principal_name && wcscmp(AuthInfo1->server_principal_name, AuthInfo2->server_principal_name)))
        return FALSE;

    /* a connection opened with the logon of explicit credentials is that account's: the identity pointer of the
     * application says nothing about it (the structure may have been filled with another account since) */
    if (!AuthInfo1->lrpc_token != !AuthInfo2->lrpc_token)
        return FALSE;

    /* nor does it for credentials of which a copy was taken: the copies are compared. Windows 10.0.19045 (measured
     * over ncacn_np and ncalrpc) gives one structure that was filled with another account a new connection, and the
     * server that account. The pointer stands for itself only when there are no credentials (NULL) or no copy. */
    if (!AuthInfo1->lrpc_token && AuthInfo1->identity == AuthInfo2->identity &&
        !AuthInfo1->nt_identity && !AuthInfo2->nt_identity)
        return TRUE;

    if (!AuthInfo1->identity || !AuthInfo2->identity)
        return FALSE;

    if (has_nt_auth_identity(AuthInfo1->AuthnSvc) && AuthInfo1->nt_identity && AuthInfo2->nt_identity)
    {
        const SEC_WINNT_AUTH_IDENTITY_W *identity1 = AuthInfo1->nt_identity;
        const SEC_WINNT_AUTH_IDENTITY_W *identity2 = AuthInfo2->nt_identity;
        /* compare user names (the lengths of the copies are in characters) */
        if (identity1->UserLength != identity2->UserLength ||
            memcmp(identity1->User, identity2->User, identity1->UserLength * sizeof(WCHAR)))
            return FALSE;
        /* compare domain names */
        if (identity1->DomainLength != identity2->DomainLength ||
            memcmp(identity1->Domain, identity2->Domain, identity1->DomainLength * sizeof(WCHAR)))
            return FALSE;
        /* compare passwords (none is kept after the logon of an ncalrpc binding: both logons succeeded, so both
         * passwords were the account's) */
        if (identity1->PasswordLength != identity2->PasswordLength ||
            memcmp(identity1->Password, identity2->Password, identity1->PasswordLength * sizeof(WCHAR)))
            return FALSE;
    }
    else
        return FALSE;

    return TRUE;
}

/*
 * Whether the number is an authentication service of Windows (RPC_C_AUTHN_*) or one of the security packages that
 * this system lists. Only the services that matter at the level none need no package enumeration.
 */
static BOOL rpcrt4_authn_svc_known(ULONG AuthnSvc)
{
    ULONG count, i;
    PSecPkgInfoW packages;
    BOOL known = FALSE;

    switch (AuthnSvc)
    {
    case RPC_C_AUTHN_WINNT:
    case RPC_C_AUTHN_GSS_NEGOTIATE:
    case RPC_C_AUTHN_GSS_KERBEROS:
    case RPC_C_AUTHN_GSS_SCHANNEL:
        return TRUE;
    }

    if (EnumerateSecurityPackagesW(&count, &packages) != SEC_E_OK)
        return FALSE;
    for (i = 0; i < count; i++)
    {
        if (packages[i].wRPCID == AuthnSvc)
        {
            known = TRUE;
            break;
        }
    }
    FreeContextBuffer(packages);
    return known;
}

/*
 * ncalrpc authenticates the caller in the transport: rpcrt4_ncalrpc_authorize and
 * rpcrt4_ncalrpc_secure_packet do not call an SSP, as LRPC does not on Windows.
 * Only NTLM and the default service are taken on a local binding (as on Windows);
 * it must not depend on whether the NTLM package is present: the SSP is not used.
 */
static BOOL is_lrpc_authn_svc(const RpcBinding *bind, ULONG AuthnSvc)
{
    return bind->Protseq && !strcmp(bind->Protseq, "ncalrpc") && has_nt_auth_identity(AuthnSvc);
}

/*
 * The level of RPC_C_AUTHN_LEVEL_DEFAULT. Windows 10.0.19045 (measured with NTLM over ncacn_np and ncalrpc, the
 * caller's own and explicit credentials, with and without a QOS) authenticates such a binding: over ncacn_np the
 * binding reports the connect level and the server gets the credentials of the binding, as at the connect level;
 * over ncalrpc as at any other level. Taking it as the level none dropped the credentials: the server got the
 * caller's own identity instead of the account the caller named. The default level with no service at all is not
 * measured and stays the level none.
 */
static ULONG rpcrt4_default_authn_level(ULONG AuthnLevel, ULONG AuthnSvc)
{
    if (AuthnLevel != RPC_C_AUTHN_LEVEL_DEFAULT)
        return AuthnLevel;
    return AuthnSvc == RPC_C_AUTHN_NONE ? RPC_C_AUTHN_LEVEL_NONE : RPC_C_AUTHN_LEVEL_CONNECT;
}

/*
 * Explicit credentials over ncalrpc that name no user but give a domain or a password: Windows 10.0.19045 (measured
 * with NTLM at the connect level: an empty user with a password and a domain, no user with a domain only) fails
 * RpcBindingSetAuthInfoEx with status 14 (the value of RPC_S_OUT_OF_MEMORY; no memory is short). Credentials with no
 * field at all are not measured and stay the caller's own.
 */
static BOOL lrpc_identity_without_user(RPC_AUTH_IDENTITY_HANDLE AuthIdentity)
{
    const SEC_WINNT_AUTH_IDENTITY_W *id = AuthIdentity;

    if (!id || (id->User && id->UserLength))
        return FALSE;
    return (id->Domain && id->DomainLength) || (id->Password && id->PasswordLength);
}

/* Takes Principal (heap, or NULL) */
static RPC_STATUS set_lrpc_auth_info(RpcBinding *bind, ULONG AuthnLevel, ULONG AuthnSvc,
                                     RPC_AUTH_IDENTITY_HANDLE AuthIdentity, WCHAR *Principal)
{
    RpcAuthInfo *new_auth_info;
    CredHandle cred;
    TimeStamp exp = { 0 };
    RPC_STATUS r;

    TRACE("no package for service %lu: the ncalrpc transport authenticates the caller\n", AuthnSvc);
    SecInvalidateHandle(&cred);
    r = RpcAuthInfo_Create(AuthnLevel, AuthnSvc, cred, exp, 0, AuthIdentity, &new_auth_info);
    if (r != RPC_S_OK)
    {
        free(Principal);
        return r;
    }
    new_auth_info->server_principal_name = Principal;

    /*
     * Explicit credentials. Windows (10.0.19045, NTLM, measured at the connect and privacy levels) logs them on here:
     * a wrong password fails this call with ERROR_ACCESS_DENIED and no connection is made; with the right one the
     * server gets a token of that account from a network logon (the NETWORK group and a logon SID, no INTERACTIVE,
     * medium integrity, token source "Advapi") at the impersonation level of the QOS. The token is kept with the
     * authentication information and opens its connections (rpcrt4_ncalrpc_open); the password is not kept. A failed
     * logon leaves the binding as it was: nothing falls back to the caller's own identity.
     * Credentials without a user name that give a domain or a password were refused before (see
     * lrpc_identity_without_user); credentials with no field at all are not logged on (not measured): the connection
     * is the caller's, as before.
     */
    if (new_auth_info->nt_identity && new_auth_info->nt_identity->User && new_auth_info->nt_identity->UserLength)
    {
        SEC_WINNT_AUTH_IDENTITY_W *id = new_auth_info->nt_identity;
        BOOL logged_on;

        logged_on = LogonUserW(id->User, id->DomainLength ? id->Domain : NULL, id->Password ? id->Password : L"",
                               LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &new_auth_info->lrpc_token);
        if (!logged_on)
        {
            WARN("the logon of the explicit credentials failed: %lu\n", GetLastError());
            new_auth_info->lrpc_token = NULL;
        }
        rpcrt4_wipe_password(id);
        if (!logged_on)
        {
            RpcAuthInfo_Release(new_auth_info);
            return ERROR_ACCESS_DENIED;
        }
    }
    if (bind->AuthInfo) RpcAuthInfo_Release(bind->AuthInfo);
    bind->AuthInfo = new_auth_info;
    return RPC_S_OK;
}

static RPC_STATUS RpcQualityOfService_Create(const RPC_SECURITY_QOS *qos_src, BOOL unicode, RpcQualityOfService **qos_dst)
{
    RpcQualityOfService *qos = malloc(sizeof(*qos));
    RPC_STATUS status = RPC_S_OUT_OF_RESOURCES;

    if (!qos)
        return RPC_S_OUT_OF_RESOURCES;

    qos->refs = 1;
    qos->qos = malloc(sizeof(*qos->qos));
    if (!qos->qos) goto error;
    qos->qos->Version = qos_src->Version;
    qos->qos->Capabilities = qos_src->Capabilities;
    qos->qos->IdentityTracking = qos_src->IdentityTracking;
    qos->qos->ImpersonationType = qos_src->ImpersonationType;
    qos->qos->AdditionalSecurityInfoType = 0;

    if (qos_src->Version >= 2)
    {
        const RPC_SECURITY_QOS_V2_W *qos_src2 = (const RPC_SECURITY_QOS_V2_W *)qos_src;
        qos->qos->AdditionalSecurityInfoType = qos_src2->AdditionalSecurityInfoType;
        if (qos_src2->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP)
        {
            const RPC_HTTP_TRANSPORT_CREDENTIALS_W *http_credentials_src = qos_src2->u.HttpCredentials;
            RPC_HTTP_TRANSPORT_CREDENTIALS_W *http_credentials_dst;

            /* the status of Windows 10 (19045) when there is no memory for a copy of the credentials */
            status = RPC_S_OUT_OF_MEMORY;
            http_credentials_dst = malloc(sizeof(*http_credentials_dst));
            qos->qos->u.HttpCredentials = http_credentials_dst;
            if (!http_credentials_dst) goto error;
            http_credentials_dst->TransportCredentials = NULL;
            http_credentials_dst->Flags = http_credentials_src->Flags;
            http_credentials_dst->AuthenticationTarget = http_credentials_src->AuthenticationTarget;
            http_credentials_dst->NumberOfAuthnSchemes = http_credentials_src->NumberOfAuthnSchemes;
            http_credentials_dst->AuthnSchemes = NULL;
            http_credentials_dst->ServerCertificateSubject = NULL;
            if (http_credentials_src->TransportCredentials)
            {
                SEC_WINNT_AUTH_IDENTITY_W *cred_dst;
                cred_dst = http_credentials_dst->TransportCredentials = calloc(1, sizeof(*cred_dst));
                if (!cred_dst) goto error;
                cred_dst->Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE;
                if (unicode)
                {
                    const SEC_WINNT_AUTH_IDENTITY_W *cred_src = http_credentials_src->TransportCredentials;
                    cred_dst->UserLength = cred_src->UserLength;
                    cred_dst->PasswordLength = cred_src->PasswordLength;
                    cred_dst->DomainLength = cred_src->DomainLength;
                    cred_dst->User = RPCRT4_strndupW(cred_src->User, cred_src->UserLength);
                    cred_dst->Password = RPCRT4_strndupW(cred_src->Password, cred_src->PasswordLength);
                    cred_dst->Domain = RPCRT4_strndupW(cred_src->Domain, cred_src->DomainLength);
                    /* a string that was not given stays NULL */
                    if ((cred_src->User && !cred_dst->User) || (cred_src->Password && !cred_dst->Password) ||
                        (cred_src->Domain && !cred_dst->Domain))
                        goto error;
                }
                else
                {
                    const SEC_WINNT_AUTH_IDENTITY_A *cred_src = (const SEC_WINNT_AUTH_IDENTITY_A *)http_credentials_src->TransportCredentials;
                    cred_dst->UserLength = MultiByteToWideChar(CP_ACP, 0, (char *)cred_src->User, cred_src->UserLength, NULL, 0);
                    cred_dst->DomainLength = MultiByteToWideChar(CP_ACP, 0, (char *)cred_src->Domain, cred_src->DomainLength, NULL, 0);
                    cred_dst->PasswordLength = MultiByteToWideChar(CP_ACP, 0, (char *)cred_src->Password, cred_src->PasswordLength, NULL, 0);
                    cred_dst->User = malloc(cred_dst->UserLength * sizeof(WCHAR));
                    cred_dst->Password = malloc(cred_dst->PasswordLength * sizeof(WCHAR));
                    cred_dst->Domain = malloc(cred_dst->DomainLength * sizeof(WCHAR));
                    if (!cred_dst->User || !cred_dst->Password || !cred_dst->Domain) goto error;
                    MultiByteToWideChar(CP_ACP, 0, (char *)cred_src->User, cred_src->UserLength, cred_dst->User, cred_dst->UserLength);
                    MultiByteToWideChar(CP_ACP, 0, (char *)cred_src->Domain, cred_src->DomainLength, cred_dst->Domain, cred_dst->DomainLength);
                    MultiByteToWideChar(CP_ACP, 0, (char *)cred_src->Password, cred_src->PasswordLength, cred_dst->Password, cred_dst->PasswordLength);
                }
            }
            if (http_credentials_src->NumberOfAuthnSchemes)
            {
                http_credentials_dst->AuthnSchemes = malloc(http_credentials_src->NumberOfAuthnSchemes * sizeof(*http_credentials_dst->AuthnSchemes));
                if (!http_credentials_dst->AuthnSchemes) goto error;
                memcpy(http_credentials_dst->AuthnSchemes, http_credentials_src->AuthnSchemes, http_credentials_src->NumberOfAuthnSchemes * sizeof(*http_credentials_dst->AuthnSchemes));
            }
            if (http_credentials_src->ServerCertificateSubject)
            {
                if (unicode)
                    http_credentials_dst->ServerCertificateSubject =
                        RPCRT4_strndupW(http_credentials_src->ServerCertificateSubject,
                                        lstrlenW(http_credentials_src->ServerCertificateSubject));
                else
                    http_credentials_dst->ServerCertificateSubject =
                        RPCRT4_strdupAtoW((char *)http_credentials_src->ServerCertificateSubject);
                if (!http_credentials_dst->ServerCertificateSubject) goto error;
            }
        }
    }
    *qos_dst = qos;
    return RPC_S_OK;

error:
    if (qos->qos)
    {
        if (qos->qos->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP &&
            qos->qos->u.HttpCredentials)
        {
            if (qos->qos->u.HttpCredentials->TransportCredentials)
            {
                free(qos->qos->u.HttpCredentials->TransportCredentials->User);
                free(qos->qos->u.HttpCredentials->TransportCredentials->Domain);
                RPCRT4_FreeSecret(qos->qos->u.HttpCredentials->TransportCredentials->Password);
                free(qos->qos->u.HttpCredentials->TransportCredentials);
            }
            free(qos->qos->u.HttpCredentials->AuthnSchemes);
            free(qos->qos->u.HttpCredentials->ServerCertificateSubject);
            free(qos->qos->u.HttpCredentials);
        }
        free(qos->qos);
    }
    free(qos);
    return status;
}

ULONG RpcQualityOfService_AddRef(RpcQualityOfService *qos)
{
    return InterlockedIncrement(&qos->refs);
}

ULONG RpcQualityOfService_Release(RpcQualityOfService *qos)
{
    ULONG refs = InterlockedDecrement(&qos->refs);

    if (!refs)
    {
        if (qos->qos->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP)
        {
            if (qos->qos->u.HttpCredentials->TransportCredentials)
            {
                free(qos->qos->u.HttpCredentials->TransportCredentials->User);
                free(qos->qos->u.HttpCredentials->TransportCredentials->Domain);
                RPCRT4_FreeSecret(qos->qos->u.HttpCredentials->TransportCredentials->Password);
                free(qos->qos->u.HttpCredentials->TransportCredentials);
            }
            free(qos->qos->u.HttpCredentials->AuthnSchemes);
            free(qos->qos->u.HttpCredentials->ServerCertificateSubject);
            free(qos->qos->u.HttpCredentials);
        }
        free(qos->qos);
        free(qos);
    }
    return refs;
}

BOOL RpcQualityOfService_IsEqual(const RpcQualityOfService *qos1, const RpcQualityOfService *qos2)
{
    if (qos1 == qos2)
        return TRUE;

    if (!qos1 || !qos2)
        return FALSE;

    TRACE("qos1 = { %ld %ld %ld %ld }, qos2 = { %ld %ld %ld %ld }\n",
        qos1->qos->Capabilities, qos1->qos->IdentityTracking,
        qos1->qos->ImpersonationType, qos1->qos->AdditionalSecurityInfoType,
        qos2->qos->Capabilities, qos2->qos->IdentityTracking,
        qos2->qos->ImpersonationType, qos2->qos->AdditionalSecurityInfoType);

    if ((qos1->qos->Capabilities != qos2->qos->Capabilities) ||
        (qos1->qos->IdentityTracking != qos2->qos->IdentityTracking) ||
        (qos1->qos->ImpersonationType != qos2->qos->ImpersonationType) ||
        (qos1->qos->AdditionalSecurityInfoType != qos2->qos->AdditionalSecurityInfoType))
        return FALSE;

    if (qos1->qos->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP)
    {
        const RPC_HTTP_TRANSPORT_CREDENTIALS_W *http_credentials1 = qos1->qos->u.HttpCredentials;
        const RPC_HTTP_TRANSPORT_CREDENTIALS_W *http_credentials2 = qos2->qos->u.HttpCredentials;

        if (http_credentials1->Flags != http_credentials2->Flags)
            return FALSE;

        if (http_credentials1->AuthenticationTarget != http_credentials2->AuthenticationTarget)
            return FALSE;

        if (http_credentials1->NumberOfAuthnSchemes != http_credentials2->NumberOfAuthnSchemes)
            return FALSE;

        if ((!http_credentials1->AuthnSchemes && http_credentials2->AuthnSchemes) ||
            (http_credentials1->AuthnSchemes && !http_credentials2->AuthnSchemes))
            return FALSE;

        if (memcmp(http_credentials1->AuthnSchemes, http_credentials2->AuthnSchemes,
                   http_credentials1->NumberOfAuthnSchemes * sizeof(http_credentials1->AuthnSchemes[0])))
            return FALSE;

        /* server certificate subject not currently used */

        if (http_credentials1->TransportCredentials != http_credentials2->TransportCredentials)
        {
            const SEC_WINNT_AUTH_IDENTITY_W *identity1 = http_credentials1->TransportCredentials;
            const SEC_WINNT_AUTH_IDENTITY_W *identity2 = http_credentials2->TransportCredentials;

            if (!identity1 || !identity2)
                return FALSE;

            /* compare user names */
            if (identity1->UserLength != identity2->UserLength ||
                memcmp(identity1->User, identity2->User, identity1->UserLength * sizeof(WCHAR)))
                return FALSE;
            /* compare domain names */
            if (identity1->DomainLength != identity2->DomainLength ||
                memcmp(identity1->Domain, identity2->Domain, identity1->DomainLength * sizeof(WCHAR)))
                return FALSE;
            /* compare passwords */
            if (identity1->PasswordLength != identity2->PasswordLength ||
                memcmp(identity1->Password, identity2->Password, identity1->PasswordLength * sizeof(WCHAR)))
                return FALSE;
        }
    }

    return TRUE;
}

/***********************************************************************
 *             RpcRevertToSelf (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcRevertToSelf(void)
{
    TRACE("\n");
    return RpcRevertToSelfEx(NULL);
}

/***********************************************************************
 *             RpcMgmtSetComTimeout (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtSetComTimeout(RPC_BINDING_HANDLE BindingHandle, unsigned int Timeout)
{
    FIXME("(%p, %d): stub\n", BindingHandle, Timeout);
    return RPC_S_OK;
}

/***********************************************************************
 *             RpcBindingInqAuthInfoExA (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingInqAuthInfoExA( RPC_BINDING_HANDLE Binding, RPC_CSTR *ServerPrincName, ULONG *AuthnLevel,
                          ULONG *AuthnSvc, RPC_AUTH_IDENTITY_HANDLE *AuthIdentity, ULONG *AuthzSvc,
                          ULONG RpcQosVersion, RPC_SECURITY_QOS *SecurityQOS )
{
    RPC_STATUS status;
    RPC_WSTR principal;

    TRACE("%p %p %p %p %p %p %lu %p\n", Binding, ServerPrincName, AuthnLevel,
          AuthnSvc, AuthIdentity, AuthzSvc, RpcQosVersion, SecurityQOS);

    status = RpcBindingInqAuthInfoExW(Binding, ServerPrincName ? &principal : NULL, AuthnLevel,
                                      AuthnSvc, AuthIdentity, AuthzSvc, RpcQosVersion, SecurityQOS);
    if (status == RPC_S_OK && ServerPrincName)
    {
        *ServerPrincName = (RPC_CSTR)RPCRT4_strdupWtoA(principal);
        RpcStringFreeW(&principal);
        if (!*ServerPrincName) return RPC_S_OUT_OF_MEMORY;
    }

    return status;
}

/***********************************************************************
 *             RpcBindingInqAuthInfoExW (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingInqAuthInfoExW( RPC_BINDING_HANDLE Binding, RPC_WSTR *ServerPrincName, ULONG *AuthnLevel,
                          ULONG *AuthnSvc, RPC_AUTH_IDENTITY_HANDLE *AuthIdentity, ULONG *AuthzSvc,
                          ULONG RpcQosVersion, RPC_SECURITY_QOS *SecurityQOS )
{
    RpcBinding *bind = Binding;

    TRACE("%p %p %p %p %p %p %lu %p\n", Binding, ServerPrincName, AuthnLevel,
          AuthnSvc, AuthIdentity, AuthzSvc, RpcQosVersion, SecurityQOS);

    if (!bind->AuthInfo) return RPC_S_BINDING_HAS_NO_AUTH;

    /*
     * The binding's QOS. Windows 10.0.19045 (measured with NTLM over ncacn_np and ncalrpc, QOS version 1) gives the
     * impersonation type that was set, and the impersonation level for a binding set without a QOS. Only the fields
     * of version 1 are written, whatever the version asked for; the others are left as the caller gave them (not
     * measured). Without a QOS the capabilities and the identity tracking are those this binding's connections use
     * (default capabilities, dynamic tracking; not measured).
     */
    if (SecurityQOS)
    {
        if (bind->QOS)
        {
            SecurityQOS->Capabilities = bind->QOS->qos->Capabilities;
            SecurityQOS->IdentityTracking = bind->QOS->qos->IdentityTracking;
            SecurityQOS->ImpersonationType = bind->QOS->qos->ImpersonationType;
        }
        else
        {
            SecurityQOS->Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
            SecurityQOS->IdentityTracking = RPC_C_QOS_IDENTITY_DYNAMIC;
            SecurityQOS->ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
        }
    }

    if (ServerPrincName)
    {
        if (bind->AuthInfo->server_principal_name)
        {
            *ServerPrincName = wcsdup(bind->AuthInfo->server_principal_name);
            if (!*ServerPrincName) return RPC_S_OUT_OF_MEMORY;
        }
        else *ServerPrincName = NULL;
    }
    /* ncalrpc reports packet privacy whatever level was set (Windows 10.0.19045, measured at the levels 2, 4, 5 and 6):
     * the transport is local, and the server is told the same (rpcrt4_ncalrpc_inquire_auth_client) */
    if (AuthnLevel)
        *AuthnLevel = bind->Protseq && !strcmp(bind->Protseq, "ncalrpc") ? RPC_C_AUTHN_LEVEL_PKT_PRIVACY
                                                                       : bind->AuthInfo->AuthnLevel;
    if (AuthnSvc) *AuthnSvc = bind->AuthInfo->AuthnSvc;
    if (AuthIdentity) *AuthIdentity = bind->AuthInfo->identity;
    if (AuthzSvc)
    {
        FIXME("authorization service not implemented\n");
        *AuthzSvc = RPC_C_AUTHZ_NONE;
    }

    return RPC_S_OK;
}

/***********************************************************************
 *             RpcBindingInqAuthInfoA (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingInqAuthInfoA( RPC_BINDING_HANDLE Binding, RPC_CSTR *ServerPrincName, ULONG *AuthnLevel,
                        ULONG *AuthnSvc, RPC_AUTH_IDENTITY_HANDLE *AuthIdentity, ULONG *AuthzSvc )
{
    return RpcBindingInqAuthInfoExA(Binding, ServerPrincName, AuthnLevel, AuthnSvc, AuthIdentity,
                                    AuthzSvc, 0, NULL);
}

/***********************************************************************
 *             RpcBindingInqAuthInfoW (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingInqAuthInfoW( RPC_BINDING_HANDLE Binding, RPC_WSTR *ServerPrincName, ULONG *AuthnLevel,
                        ULONG *AuthnSvc, RPC_AUTH_IDENTITY_HANDLE *AuthIdentity, ULONG *AuthzSvc )
{
    return RpcBindingInqAuthInfoExW(Binding, ServerPrincName, AuthnLevel, AuthnSvc, AuthIdentity,
                                    AuthzSvc, 0, NULL);
}

/***********************************************************************
 *             RpcBindingInqAuthClientA (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingInqAuthClientA( RPC_BINDING_HANDLE ClientBinding, RPC_AUTHZ_HANDLE *Privs,
                          RPC_CSTR *ServerPrincName, ULONG *AuthnLevel, ULONG *AuthnSvc,
                          ULONG *AuthzSvc )
{
    return RpcBindingInqAuthClientExA(ClientBinding, Privs, ServerPrincName, AuthnLevel,
                                      AuthnSvc, AuthzSvc, 0);
}

/***********************************************************************
 *             RpcBindingInqAuthClientW (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingInqAuthClientW( RPC_BINDING_HANDLE ClientBinding, RPC_AUTHZ_HANDLE *Privs,
                          RPC_WSTR *ServerPrincName, ULONG *AuthnLevel, ULONG *AuthnSvc,
                          ULONG *AuthzSvc )
{
    return RpcBindingInqAuthClientExW(ClientBinding, Privs, ServerPrincName, AuthnLevel,
                                      AuthnSvc, AuthzSvc, 0);
}

/***********************************************************************
 *             RpcBindingInqAuthClientExA (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingInqAuthClientExA( RPC_BINDING_HANDLE ClientBinding, RPC_AUTHZ_HANDLE *Privs,
                            RPC_CSTR *ServerPrincName, ULONG *AuthnLevel, ULONG *AuthnSvc,
                            ULONG *AuthzSvc, ULONG Flags )
{
    RPC_STATUS status;
    RPC_WSTR principal;

    TRACE("%p %p %p %p %p %p 0x%lx\n", ClientBinding, Privs, ServerPrincName, AuthnLevel,
          AuthnSvc, AuthzSvc, Flags);

    status = RpcBindingInqAuthClientExW(ClientBinding, Privs, ServerPrincName ? &principal : NULL,
                                        AuthnLevel, AuthnSvc, AuthzSvc, Flags);
    if (status == RPC_S_OK && ServerPrincName)
    {
        *ServerPrincName = (RPC_CSTR)RPCRT4_strdupWtoA(principal);
        if (!*ServerPrincName && principal) status = RPC_S_OUT_OF_MEMORY;
        RpcStringFreeW(&principal);
    }

    return status;
}

/***********************************************************************
 *             RpcBindingInqAuthClientExW (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingInqAuthClientExW( RPC_BINDING_HANDLE ClientBinding, RPC_AUTHZ_HANDLE *Privs,
                            RPC_WSTR *ServerPrincName, ULONG *AuthnLevel, ULONG *AuthnSvc,
                            ULONG *AuthzSvc, ULONG Flags )
{
    RpcBinding *bind;

    TRACE("%p %p %p %p %p %p 0x%lx\n", ClientBinding, Privs, ServerPrincName, AuthnLevel,
          AuthnSvc, AuthzSvc, Flags);

    if (!ClientBinding) ClientBinding = I_RpcGetCurrentCallHandle();
    if (!ClientBinding) return RPC_S_INVALID_BINDING;

    bind = ClientBinding;
    if (!bind->FromConn) return RPC_S_INVALID_BINDING;

    return rpcrt4_conn_inquire_auth_client(bind->FromConn, Privs,
                                           ServerPrincName, AuthnLevel,
                                           AuthnSvc, AuthzSvc, Flags);
}

/*
 * Copies NAME (NULL: none, length 0) into the caller's buffer of *LENGTH bytes. *LENGTH gets the bytes needed with the
 * terminator, also when the buffer is absent or too small; *FITS is then cleared and the buffer is not written (R-47).
 * The A variant fails a name with a character the ANSI code page does not have rather than return a lossy name.
 */
static RPC_STATUS rpcrt4_copy_principal(const WCHAR *name, BOOL ansi, void *buffer, unsigned long *length, BOOL *fits)
{
    unsigned long needed;
    BOOL lossy = FALSE, utf8 = GetACP() == CP_UTF8;

    if (!name)
    {
        *length = 0;
        return RPC_S_OK;
    }
    if (ansi)
    {
        needed = WideCharToMultiByte(CP_ACP, utf8 ? 0 : WC_NO_BEST_FIT_CHARS, name, -1, NULL, 0, NULL,
                                     utf8 ? NULL : &lossy);
        if (!needed || lossy) return ERROR_NO_UNICODE_TRANSLATION;
    }
    else needed = (lstrlenW(name) + 1) * sizeof(WCHAR);
    if (!buffer || *length < needed)
    {
        *length = needed;
        *fits = FALSE;
        return RPC_S_OK;
    }
    if (ansi) WideCharToMultiByte(CP_ACP, utf8 ? 0 : WC_NO_BEST_FIT_CHARS, name, -1, buffer, needed, NULL, NULL);
    else memcpy(buffer, name, needed);
    *length = needed;
    return RPC_S_OK;
}

static unsigned long rpcrt4_protseq_constant(const char *protseq)
{
    if (!protseq) return 0;
    if (!strcmp(protseq, "ncalrpc")) return RPC_PROTSEQ_LRPC;
    if (!strcmp(protseq, "ncacn_ip_tcp")) return RPC_PROTSEQ_TCP;
    if (!strcmp(protseq, "ncacn_np")) return RPC_PROTSEQ_NMP;
    if (!strcmp(protseq, "ncacn_http")) return RPC_PROTSEQ_HTTP;
    return 0;
}

/*
 * RpcServerInqCallAttributesA/W: the attributes of the call that CLIENTBINDING (NULL: the current call) serves, in an
 * RPC_CALL_ATTRIBUTES_V1, V2 or V3 structure chosen by its Version, for the Flags given in it. Only the fields of that
 * version are read or written, whatever the flags ask (a V1 structure with RPC_QUERY_CLIENT_ID faults on Windows,
 * R-50; here the flag is ignored). The row ids are those of the Windows 10 19045 measurement the values follow.
 */
static RPC_STATUS rpcrt4_inq_call_attributes(RPC_BINDING_HANDLE ClientBinding, void *RpcCallAttributes, BOOL ansi)
{
    RPC_CALL_ATTRIBUTES_V3_W *attr = RpcCallAttributes;
    RpcBinding *bind;
    RpcConnection *conn;
    RPC_AUTHZ_HANDLE privs = NULL;
    RPC_WSTR server_principal = NULL;
    WCHAR *client_principal = NULL;
    ULONG authn_level = 0, authn_svc = 0, pid = 0;
    BOOL authenticated = TRUE, fits = TRUE, current, local = FALSE;
    unsigned long protseq;
    unsigned short opnum;
    UUID interface_id;
    RPC_STATUS status, name_status = RPC_S_OK, address_status = RPC_S_OK;

    TRACE("%p %p\n", ClientBinding, RpcCallAttributes);

    /* R-50: Version 0 and above 3 are ERROR_INVALID_PARAMETER, nothing written */
    if (!attr || attr->Version < 1 || attr->Version > 3) return ERROR_INVALID_PARAMETER;

    current = !ClientBinding || ClientBinding == I_RpcGetCurrentCallHandle();
    if (!ClientBinding) ClientBinding = I_RpcGetCurrentCallHandle();
    if (!ClientBinding) return RPC_S_NO_CALL_ACTIVE;
    bind = ClientBinding;
    /* R-55: a client binding is RPC_S_INVALID_BINDING */
    if (!bind->server || !bind->FromConn) return RPC_S_INVALID_BINDING;
    conn = bind->FromConn;
    protseq = rpcrt4_protseq_constant(bind->Protseq);

    TRACE("version %u flags 0x%lx protseq %s\n", attr->Version, attr->Flags, debugstr_a(bind->Protseq));

    /* R-50, R-51: the local address with a Version 1 structure is refused before anything is written (87 over tcp) */
    if (attr->Version == 1 && (attr->Flags & RPC_QUERY_CALL_LOCAL_ADDRESS))
        return protseq == RPC_PROTSEQ_TCP ? ERROR_INVALID_PARAMETER : RPC_S_CANNOT_SUPPORT;
    /* R-54: the client's process id exists for ncalrpc only; elsewhere the flag is refused before anything is
     * written, also on an unauthenticated call. A Version 1 structure ignores the flag (R-50). */
    if (attr->Version >= 2 && (attr->Flags & RPC_QUERY_CLIENT_PID) && protseq != RPC_PROTSEQ_LRPC)
        return RPC_S_CANNOT_SUPPORT;

    /* R-48: an ncalrpc call always answers PKT_PRIVACY and WINNT here, whatever the client set on its binding (none,
     * any level, any impersonation type), and is never RPC_S_BINDING_HAS_NO_AUTH. R-54: ncacn_np and ncacn_ip_tcp
     * answer what the client negotiated, and an unauthenticated call is RPC_S_BINDING_HAS_NO_AUTH. */
    status = rpcrt4_conn_inquire_auth_client(conn, (attr->Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME) ? &privs : NULL,
                                             (attr->Flags & RPC_QUERY_SERVER_PRINCIPAL_NAME) ? &server_principal : NULL,
                                             &authn_level, &authn_svc, NULL, 0);
    if (status == RPC_S_BINDING_HAS_NO_AUTH)
    {
        /* R-54: a call without authentication has attributes only for a caller that says it does not need them */
        if (attr->Version < 2 || !(attr->Flags & RPC_QUERY_NO_AUTH_REQUIRED)) return status;
        authenticated = FALSE;
        authn_level = RPC_C_AUTHN_LEVEL_NONE;
        authn_svc = RPC_C_AUTHN_NONE;
    }
    else if (status != RPC_S_OK) return status;

    if (attr->Flags & RPC_QUERY_SERVER_PRINCIPAL_NAME)
        name_status = rpcrt4_copy_principal(authenticated ? server_principal : NULL, ansi, attr->ServerPrincipalName,
                                            &attr->ServerPrincipalNameBufferLength, &fits);
    if ((attr->Flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME) && name_status == RPC_S_OK)
    {
        /* R-52: a client whose name cannot be read is an error (ERROR_NONE_MAPPED for an unmapped SID), its length
         * is not written and the other fields are filled */
        if (authenticated)
        {
            if (protseq == RPC_PROTSEQ_LRPC) name_status = rpcrt4_conn_np_client_principal(conn, &client_principal);
            else if (privs && !(client_principal = wcsdup(privs))) name_status = RPC_S_OUT_OF_MEMORY;
        }
        if (name_status == RPC_S_OK)
            name_status = rpcrt4_copy_principal(client_principal, ansi, attr->ClientPrincipalName,
                                                &attr->ClientPrincipalNameBufferLength, &fits);
    }
    attr->AuthenticationLevel = authn_level;
    attr->AuthenticationService = authn_svc;
    /* R-48, R-54: FALSE for every ncalrpc client (anonymous ones too) and for an unauthenticated ncacn_np call */
    attr->NullSession = FALSE;

    if (attr->Version >= 2)
    {
        attr->KernelModeCaller = FALSE;
        attr->ProtocolSequence = protseq;
        /* R-54: an ncalrpc or ncacn_np client from this machine is local, with ncalrpc its process id; tcp is
         * unknown even over loopback. Here a pipe client is local when the pipe was opened on this machine. */
        if ((attr->Flags & (RPC_QUERY_IS_CLIENT_LOCAL | RPC_QUERY_CLIENT_PID)) &&
            (protseq == RPC_PROTSEQ_LRPC || protseq == RPC_PROTSEQ_NMP))
            rpcrt4_conn_np_client_locality(conn, &local, &pid);
        if (attr->Flags & RPC_QUERY_IS_CLIENT_LOCAL)
            attr->IsClientLocal = local ? rcclLocal : rcclClientUnknownLocality;
        if (attr->Flags & RPC_QUERY_CLIENT_PID)
            attr->ClientPID = ULongToHandle(local ? pid : 0);
        attr->CallStatus = RPC_CALL_STATUS_IN_PROGRESS;
        attr->CallType = rctNormal;
        if (attr->Flags & RPC_QUERY_CALL_LOCAL_ADDRESS)
        {
            /* R-51: ncalrpc and ncacn_np have no local address: RPC_S_CANNOT_SUPPORT, the caller's structure not
             * written, the other fields filled. Over tcp Windows gives the address; that is not implemented here. */
            if (protseq == RPC_PROTSEQ_TCP) FIXME("RPC_QUERY_CALL_LOCAL_ADDRESS not implemented for tcp\n");
            address_status = RPC_S_CANNOT_SUPPORT;
        }
        if (current && RPCRT4_GetThreadCurrentCallInfo(&opnum, &interface_id))
        {
            attr->OpNum = opnum;
            attr->InterfaceUuid = interface_id;
        }
        else
        {
            attr->OpNum = 0;
            memset(&attr->InterfaceUuid, 0, sizeof(attr->InterfaceUuid));
        }
    }
    if (attr->Version >= 3 && (attr->Flags & RPC_QUERY_CLIENT_ID))
    {
        FIXME("RPC_QUERY_CLIENT_ID not implemented\n");
        attr->ClientIdentifierBufferLength = 0;
    }

    RpcStringFreeW(&server_principal);
    free(client_principal);
    if (name_status != RPC_S_OK) return name_status;
    if (address_status != RPC_S_OK) return address_status;
    /* R-47: a name that does not fit is ERROR_MORE_DATA, with every other field filled */
    return fits ? RPC_S_OK : ERROR_MORE_DATA;
}

/***********************************************************************
 *             RpcServerInqCallAttributesW (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcServerInqCallAttributesW(RPC_BINDING_HANDLE ClientBinding, void *RpcCallAttributes)
{
    return rpcrt4_inq_call_attributes(ClientBinding, RpcCallAttributes, FALSE);
}

/***********************************************************************
 *             RpcServerInqCallAttributesA (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcServerInqCallAttributesA(RPC_BINDING_HANDLE ClientBinding, void *RpcCallAttributes)
{
    return rpcrt4_inq_call_attributes(ClientBinding, RpcCallAttributes, TRUE);
}

/***********************************************************************
 *             RpcBindingServerFromClient (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingServerFromClient(RPC_BINDING_HANDLE ClientBinding, RPC_BINDING_HANDLE* ServerBinding)
{
    RpcBinding* bind = ClientBinding;
    RpcBinding* NewBinding;
    RPC_STATUS status;

    if (!bind)
        bind = I_RpcGetCurrentCallHandle();

    if (!bind->server)
        return RPC_S_INVALID_BINDING;

    status = RPCRT4_AllocBinding(&NewBinding, TRUE);
    if (status != RPC_S_OK) return status;
    NewBinding->Protseq = strdup(bind->Protseq);
    NewBinding->NetworkAddr = strdup(bind->NetworkAddr);

    *ServerBinding = NewBinding;

    return RPC_S_OK;
}

static BOOL is_lrpc_anonymous(const RpcBinding *bind, ULONG AuthnLevel, ULONG AuthnSvc)
{
    return AuthnLevel == RPC_C_AUTHN_LEVEL_NONE && AuthnSvc == RPC_C_AUTHN_WINNT &&
           bind->Protseq && !strcmp(bind->Protseq, "ncalrpc");
}

/*
 * ncalrpc at the level none with the NTLM service. Windows 10.0.19045 (measured with a QOS at the impersonation
 * level) makes the call; the binding reports no authentication information (RPC_S_BINDING_HAS_NO_AUTH) and the server
 * gets an anonymous client: its impersonation token cannot be opened (ERROR_CANT_OPEN_ANONYMOUS) and it is named
 * NT AUTHORITY\ANONYMOUS LOGON. The level none with no service gives the caller's own identity there. So the binding
 * keeps no authentication information and its pipes are opened at the anonymous impersonation level: the QOS of the
 * call (or a default one when the call gives none) is taken at that level, and connections of another QOS are not
 * shared with it. Without a QOS and with explicit credentials not measured: the client is anonymous all the same.
 */
static RPC_STATUS set_lrpc_anonymous(RpcBinding *bind, RpcQualityOfService **NewQos)
{
    if (*NewQos)
        (*NewQos)->qos->ImpersonationType = RPC_C_IMP_LEVEL_ANONYMOUS;
    else
    {
        /* a version 1 QOS: no strings to convert */
        RPC_SECURITY_QOS qos = { RPC_C_SECURITY_QOS_VERSION, RPC_C_QOS_CAPABILITIES_DEFAULT,
                                 RPC_C_QOS_IDENTITY_STATIC, RPC_C_IMP_LEVEL_ANONYMOUS };
        RPC_STATUS status = RpcQualityOfService_Create(&qos, TRUE, NewQos);

        if (status != RPC_S_OK)
        {
            *NewQos = NULL;
            return status;
        }
    }
    if (bind->AuthInfo) RpcAuthInfo_Release(bind->AuthInfo);
    bind->AuthInfo = NULL;
    return RPC_S_OK;
}

/*
 * The QOS of a SetAuthInfoEx call is built into *NewQos and taken by the binding only when the whole call succeeds
 * (rpcrt4_commit_qos): a call that fails (a wrong password over ncalrpc among them) leaves the binding's earlier QOS
 * with its earlier authentication information, not the new QOS with the old credentials.
 */
static void rpcrt4_commit_qos(RpcBinding *bind, RPC_STATUS status, RpcQualityOfService *new_qos)
{
  if (status != RPC_S_OK)
  {
    if (new_qos) RpcQualityOfService_Release(new_qos);
    return;
  }
  if (bind->QOS) RpcQualityOfService_Release(bind->QOS);
  bind->QOS = new_qos;
}

/* the longest user name, domain and password that Windows 10 (19045) takes, in characters of either kind */
#define MAX_HTTP_CREDENTIAL_CHARS 32765

/* HTTP credentials name at least one authentication scheme, whatever the binding is, and go with a binding of
 * ncacn_http only. The first is measured on Windows 10 (19041). The second is what the documentation of
 * RPC_SECURITY_QOS_V2 says; Windows itself was seen to fault in such a call. A longer string than the longest one
 * is an invalid argument (measured on Windows 10, 19045). */
static RPC_STATUS rpcrt4_check_http_credentials(const RpcBinding *bind, const RPC_SECURITY_QOS *qos)
{
  const RPC_SECURITY_QOS_V2_W *qos2 = (const RPC_SECURITY_QOS_V2_W *)qos;
  const SEC_WINNT_AUTH_IDENTITY_W *id;

  if (qos->Version < 2 || qos2->AdditionalSecurityInfoType != RPC_C_AUTHN_INFO_TYPE_HTTP)
    return RPC_S_OK;
  if (!qos2->u.HttpCredentials->NumberOfAuthnSchemes)
    return RPC_S_INVALID_ARG;
  if (!bind->Protseq || strcmp(bind->Protseq, "ncacn_http"))
    return RPC_S_INVALID_ARG;
  /* the lengths are at the same place in the ANSI structure */
  id = qos2->u.HttpCredentials->TransportCredentials;
  if (id && ((id->User && id->UserLength > MAX_HTTP_CREDENTIAL_CHARS) ||
             (id->Domain && id->DomainLength > MAX_HTTP_CREDENTIAL_CHARS) ||
             (id->Password && id->PasswordLength > MAX_HTTP_CREDENTIAL_CHARS)))
    return RPC_S_INVALID_ARG;
  return RPC_S_OK;
}

static RPC_STATUS set_auth_info_ex_a( RPC_BINDING_HANDLE Binding, RPC_CSTR ServerPrincName,
                                      ULONG AuthnLevel, ULONG AuthnSvc,
                                      RPC_AUTH_IDENTITY_HANDLE AuthIdentity, ULONG AuthzSvr,
                                      RPC_SECURITY_QOS *SecurityQos, RpcQualityOfService **NewQos )
{
  RpcBinding* bind = Binding;
  SECURITY_STATUS r;
  CredHandle cred;
  TimeStamp exp;
  ULONG package_count;
  ULONG i;
  PSecPkgInfoA packages;
  ULONG cbMaxToken;

  TRACE("%p %s %lu %lu %p %lu %p\n", Binding, debugstr_a((const char*)ServerPrincName),
        AuthnLevel, AuthnSvc, AuthIdentity, AuthzSvr, SecurityQos);

  if (SecurityQos)
  {
      RPC_STATUS status;

      TRACE("SecurityQos { Version=%ld, Capabilities=0x%lx, IdentityTracking=%ld, ImpersonationLevel=%ld",
            SecurityQos->Version, SecurityQos->Capabilities, SecurityQos->IdentityTracking, SecurityQos->ImpersonationType);
      if (SecurityQos->Version >= 2)
      {
          const RPC_SECURITY_QOS_V2_A *SecurityQos2 = (const RPC_SECURITY_QOS_V2_A *)SecurityQos;
          TRACE(", AdditionalSecurityInfoType=%ld", SecurityQos2->AdditionalSecurityInfoType);
          if (SecurityQos2->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP)
              TRACE(", { %p, 0x%lx, %ld, %ld, %p(%lu), %s }",
                    SecurityQos2->u.HttpCredentials->TransportCredentials,
                    SecurityQos2->u.HttpCredentials->Flags,
                    SecurityQos2->u.HttpCredentials->AuthenticationTarget,
                    SecurityQos2->u.HttpCredentials->NumberOfAuthnSchemes,
                    SecurityQos2->u.HttpCredentials->AuthnSchemes,
                    SecurityQos2->u.HttpCredentials->AuthnSchemes ? *SecurityQos2->u.HttpCredentials->AuthnSchemes : 0,
                    SecurityQos2->u.HttpCredentials->ServerCertificateSubject);
      }
      TRACE("}\n");
      status = rpcrt4_check_http_credentials(bind, SecurityQos);
      if (status == RPC_S_OK)
        status = RpcQualityOfService_Create(SecurityQos, FALSE, NewQos);
      if (status != RPC_S_OK)
      {
          *NewQos = NULL;
          return status;
      }
  }
  else
      *NewQos = NULL;

  if (AuthnSvc == RPC_C_AUTHN_DEFAULT)
    AuthnSvc = RPC_C_AUTHN_WINNT;

  AuthnLevel = rpcrt4_default_authn_level(AuthnLevel, AuthnSvc);

  /* Windows Server 2022 (measured on bindings of every protocol sequence): a level above packet privacy is
   * unknown whatever the service is; no service goes with the level none only; an unknown service is refused
   * at every level, also at none; Kerberos needs a principal name or an identity. */
  if (AuthnLevel > RPC_C_AUTHN_LEVEL_PKT_PRIVACY)
  {
    FIXME("unknown AuthnLevel %lu\n", AuthnLevel);
    return RPC_S_UNKNOWN_AUTHN_LEVEL;
  }

  if (AuthnSvc != RPC_C_AUTHN_NONE)
  {
    if (!rpcrt4_authn_svc_known(AuthnSvc))
      return RPC_S_UNKNOWN_AUTHN_SERVICE;
    /* ncalrpc takes NTLM and the default service only (Windows Server 2022, measured): Negotiate, Kerberos
     * and schannel are unknown services there at every level */
    if (bind->Protseq && !strcmp(bind->Protseq, "ncalrpc") && AuthnSvc != RPC_C_AUTHN_WINNT &&
        AuthnSvc != RPC_C_AUTHN_DEFAULT)
      return RPC_S_UNKNOWN_AUTHN_SERVICE;
    if (AuthnSvc == RPC_C_AUTHN_GSS_KERBEROS && !ServerPrincName && !AuthIdentity &&
        !(bind->Protseq && !strcmp(bind->Protseq, "ncalrpc")))
      return RPC_S_INVALID_AUTH_IDENTITY;
  }
  else if (AuthnLevel != RPC_C_AUTHN_LEVEL_NONE)
  {
    return RPC_S_UNKNOWN_AUTHN_LEVEL;
  }

  if (is_lrpc_anonymous(bind, AuthnLevel, AuthnSvc))
    return set_lrpc_anonymous(bind, NewQos);

  if ((AuthnLevel == RPC_C_AUTHN_LEVEL_NONE) || (AuthnSvc == RPC_C_AUTHN_NONE))
  {
    if (bind->AuthInfo) RpcAuthInfo_Release(bind->AuthInfo);
    bind->AuthInfo = NULL;
    return RPC_S_OK;
  }

  /* RPC_C_AUTHN_WINNT ignores the AuthzSvr parameter */
  if (AuthzSvr && AuthnSvc != RPC_C_AUTHN_WINNT)
  {
    FIXME("unsupported AuthzSvr %lu\n", AuthzSvr);
    return RPC_S_UNKNOWN_AUTHZ_SERVICE;
  }

  /* the ncalrpc transport authenticates the caller; no package is involved, whether one exists or not */
  if (is_lrpc_authn_svc(bind, AuthnSvc))
  {
    WCHAR *principal = NULL;

    if (lrpc_identity_without_user(AuthIdentity))
      return RPC_S_OUT_OF_MEMORY;
    if (ServerPrincName && !(principal = RPCRT4_strdupAtoW((char *)ServerPrincName)))
      return RPC_S_OUT_OF_MEMORY;
    return set_lrpc_auth_info(bind, AuthnLevel, AuthnSvc, AuthIdentity, principal);
  }

  r = EnumerateSecurityPackagesA(&package_count, &packages);
  if (r != SEC_E_OK)
  {
    ERR("EnumerateSecurityPackagesA failed with error 0x%08lx\n", r);
    return RPC_S_SEC_PKG_ERROR;
  }

  for (i = 0; i < package_count; i++)
    if (packages[i].wRPCID == AuthnSvc)
        break;

  if (i == package_count)
  {
    FreeContextBuffer(packages);
    FIXME("unsupported AuthnSvc %lu\n", AuthnSvc);
    return RPC_S_UNKNOWN_AUTHN_SERVICE;
  }

  TRACE("found package %s for service %lu\n", packages[i].Name, AuthnSvc);
  r = AcquireCredentialsHandleA(NULL, packages[i].Name, SECPKG_CRED_OUTBOUND, NULL,
                                AuthIdentity, NULL, NULL, &cred, &exp);
  cbMaxToken = packages[i].cbMaxToken;
  FreeContextBuffer(packages);
  if (r == ERROR_SUCCESS)
  {
    RpcAuthInfo *new_auth_info;
    r = RpcAuthInfo_Create(AuthnLevel, AuthnSvc, cred, exp, cbMaxToken,
                           AuthIdentity, &new_auth_info);
    if (r == RPC_S_OK)
    {
      new_auth_info->server_principal_name = RPCRT4_strdupAtoW((char *)ServerPrincName);
      if (!ServerPrincName || new_auth_info->server_principal_name)
      {
        if (bind->AuthInfo) RpcAuthInfo_Release(bind->AuthInfo);
        bind->AuthInfo = new_auth_info;
      }
      else
      {
        RpcAuthInfo_Release(new_auth_info);
        r = RPC_S_OUT_OF_MEMORY;
      }
    }
    else
      FreeCredentialsHandle(&cred);
    return r;
  }
  else
  {
    ERR("AcquireCredentialsHandleA failed with error 0x%08lx\n", r);
    return RPC_S_SEC_PKG_ERROR;
  }
}

/***********************************************************************
 *             RpcBindingSetAuthInfoExA (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingSetAuthInfoExA( RPC_BINDING_HANDLE Binding, RPC_CSTR ServerPrincName,
                          ULONG AuthnLevel, ULONG AuthnSvc,
                          RPC_AUTH_IDENTITY_HANDLE AuthIdentity, ULONG AuthzSvr,
                          RPC_SECURITY_QOS *SecurityQos )
{
  RpcQualityOfService *new_qos = NULL;
  RPC_STATUS status = set_auth_info_ex_a(Binding, ServerPrincName, AuthnLevel, AuthnSvc, AuthIdentity, AuthzSvr,
                                         SecurityQos, &new_qos);

  rpcrt4_commit_qos(Binding, status, new_qos);
  return status;
}

static RPC_STATUS set_auth_info_ex_w( RPC_BINDING_HANDLE Binding, RPC_WSTR ServerPrincName, ULONG AuthnLevel,
                                      ULONG AuthnSvc, RPC_AUTH_IDENTITY_HANDLE AuthIdentity, ULONG AuthzSvr,
                                      RPC_SECURITY_QOS *SecurityQos, RpcQualityOfService **NewQos )
{
  RpcBinding* bind = Binding;
  SECURITY_STATUS r;
  CredHandle cred;
  TimeStamp exp;
  ULONG package_count;
  ULONG i;
  PSecPkgInfoW packages;
  ULONG cbMaxToken;

  TRACE("%p %s %lu %lu %p %lu %p\n", Binding, debugstr_w(ServerPrincName),
        AuthnLevel, AuthnSvc, AuthIdentity, AuthzSvr, SecurityQos);

  if (SecurityQos)
  {
      RPC_STATUS status;

      TRACE("SecurityQos { Version=%ld, Capabilities=0x%lx, IdentityTracking=%ld, ImpersonationLevel=%ld",
            SecurityQos->Version, SecurityQos->Capabilities, SecurityQos->IdentityTracking, SecurityQos->ImpersonationType);
      if (SecurityQos->Version >= 2)
      {
          const RPC_SECURITY_QOS_V2_W *SecurityQos2 = (const RPC_SECURITY_QOS_V2_W *)SecurityQos;
          TRACE(", AdditionalSecurityInfoType=%ld", SecurityQos2->AdditionalSecurityInfoType);
          if (SecurityQos2->AdditionalSecurityInfoType == RPC_C_AUTHN_INFO_TYPE_HTTP)
              TRACE(", { %p, 0x%lx, %ld, %ld, %p(%lu), %s }",
                    SecurityQos2->u.HttpCredentials->TransportCredentials,
                    SecurityQos2->u.HttpCredentials->Flags,
                    SecurityQos2->u.HttpCredentials->AuthenticationTarget,
                    SecurityQos2->u.HttpCredentials->NumberOfAuthnSchemes,
                    SecurityQos2->u.HttpCredentials->AuthnSchemes,
                    SecurityQos2->u.HttpCredentials->AuthnSchemes ? *SecurityQos2->u.HttpCredentials->AuthnSchemes : 0,
                    debugstr_w(SecurityQos2->u.HttpCredentials->ServerCertificateSubject));
      }
      TRACE("}\n");
      status = rpcrt4_check_http_credentials(bind, SecurityQos);
      if (status == RPC_S_OK)
        status = RpcQualityOfService_Create(SecurityQos, TRUE, NewQos);
      if (status != RPC_S_OK)
      {
          *NewQos = NULL;
          return status;
      }
  }
  else
      *NewQos = NULL;

  if (AuthnSvc == RPC_C_AUTHN_DEFAULT)
    AuthnSvc = RPC_C_AUTHN_WINNT;

  AuthnLevel = rpcrt4_default_authn_level(AuthnLevel, AuthnSvc);

  /* Windows Server 2022 (measured on bindings of every protocol sequence): a level above packet privacy is
   * unknown whatever the service is; no service goes with the level none only; an unknown service is refused
   * at every level, also at none; Kerberos needs a principal name or an identity. */
  if (AuthnLevel > RPC_C_AUTHN_LEVEL_PKT_PRIVACY)
  {
    FIXME("unknown AuthnLevel %lu\n", AuthnLevel);
    return RPC_S_UNKNOWN_AUTHN_LEVEL;
  }

  if (AuthnSvc != RPC_C_AUTHN_NONE)
  {
    if (!rpcrt4_authn_svc_known(AuthnSvc))
      return RPC_S_UNKNOWN_AUTHN_SERVICE;
    /* ncalrpc takes NTLM and the default service only (Windows Server 2022, measured): Negotiate, Kerberos
     * and schannel are unknown services there at every level */
    if (bind->Protseq && !strcmp(bind->Protseq, "ncalrpc") && AuthnSvc != RPC_C_AUTHN_WINNT &&
        AuthnSvc != RPC_C_AUTHN_DEFAULT)
      return RPC_S_UNKNOWN_AUTHN_SERVICE;
    if (AuthnSvc == RPC_C_AUTHN_GSS_KERBEROS && !ServerPrincName && !AuthIdentity &&
        !(bind->Protseq && !strcmp(bind->Protseq, "ncalrpc")))
      return RPC_S_INVALID_AUTH_IDENTITY;
  }
  else if (AuthnLevel != RPC_C_AUTHN_LEVEL_NONE)
  {
    return RPC_S_UNKNOWN_AUTHN_LEVEL;
  }

  if (is_lrpc_anonymous(bind, AuthnLevel, AuthnSvc))
    return set_lrpc_anonymous(bind, NewQos);

  if ((AuthnLevel == RPC_C_AUTHN_LEVEL_NONE) || (AuthnSvc == RPC_C_AUTHN_NONE))
  {
    if (bind->AuthInfo) RpcAuthInfo_Release(bind->AuthInfo);
    bind->AuthInfo = NULL;
    return RPC_S_OK;
  }

  /* RPC_C_AUTHN_WINNT ignores the AuthzSvr parameter */
  if (AuthzSvr && AuthnSvc != RPC_C_AUTHN_WINNT)
  {
    FIXME("unsupported AuthzSvr %lu\n", AuthzSvr);
    return RPC_S_UNKNOWN_AUTHZ_SERVICE;
  }

  /* the ncalrpc transport authenticates the caller; no package is involved, whether one exists or not */
  if (is_lrpc_authn_svc(bind, AuthnSvc))
  {
    WCHAR *principal = NULL;

    if (lrpc_identity_without_user(AuthIdentity))
      return RPC_S_OUT_OF_MEMORY;
    if (ServerPrincName && !(principal = wcsdup(ServerPrincName)))
      return RPC_S_OUT_OF_MEMORY;
    return set_lrpc_auth_info(bind, AuthnLevel, AuthnSvc, AuthIdentity, principal);
  }

  r = EnumerateSecurityPackagesW(&package_count, &packages);
  if (r != SEC_E_OK)
  {
    ERR("EnumerateSecurityPackagesW failed with error 0x%08lx\n", r);
    return RPC_S_SEC_PKG_ERROR;
  }

  for (i = 0; i < package_count; i++)
    if (packages[i].wRPCID == AuthnSvc)
        break;

  if (i == package_count)
  {
    FreeContextBuffer(packages);
    FIXME("unsupported AuthnSvc %lu\n", AuthnSvc);
    return RPC_S_UNKNOWN_AUTHN_SERVICE;
  }

  TRACE("found package %s for service %lu\n", debugstr_w(packages[i].Name), AuthnSvc);
  r = AcquireCredentialsHandleW(NULL, packages[i].Name, SECPKG_CRED_OUTBOUND, NULL,
                                AuthIdentity, NULL, NULL, &cred, &exp);
  cbMaxToken = packages[i].cbMaxToken;
  FreeContextBuffer(packages);
  if (r == ERROR_SUCCESS)
  {
    RpcAuthInfo *new_auth_info;
    r = RpcAuthInfo_Create(AuthnLevel, AuthnSvc, cred, exp, cbMaxToken,
                           AuthIdentity, &new_auth_info);
    if (r == RPC_S_OK)
    {
      new_auth_info->server_principal_name = wcsdup(ServerPrincName);
      if (!ServerPrincName || new_auth_info->server_principal_name)
      {
        if (bind->AuthInfo) RpcAuthInfo_Release(bind->AuthInfo);
        bind->AuthInfo = new_auth_info;
      }
      else
      {
        RpcAuthInfo_Release(new_auth_info);
        r = RPC_S_OUT_OF_MEMORY;
      }
    }
    else
      FreeCredentialsHandle(&cred);
    return r;
  }
  else
  {
    ERR("AcquireCredentialsHandleW failed with error 0x%08lx\n", r);
    return RPC_S_SEC_PKG_ERROR;
  }
}

/***********************************************************************
 *             RpcBindingSetAuthInfoExW (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingSetAuthInfoExW( RPC_BINDING_HANDLE Binding, RPC_WSTR ServerPrincName, ULONG AuthnLevel,
                          ULONG AuthnSvc, RPC_AUTH_IDENTITY_HANDLE AuthIdentity, ULONG AuthzSvr,
                          RPC_SECURITY_QOS *SecurityQos )
{
  RpcQualityOfService *new_qos = NULL;
  RPC_STATUS status = set_auth_info_ex_w(Binding, ServerPrincName, AuthnLevel, AuthnSvc, AuthIdentity, AuthzSvr,
                                         SecurityQos, &new_qos);

  rpcrt4_commit_qos(Binding, status, new_qos);
  return status;
}

/***********************************************************************
 *             RpcBindingSetAuthInfoA (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingSetAuthInfoA( RPC_BINDING_HANDLE Binding, RPC_CSTR ServerPrincName, ULONG AuthnLevel,
                        ULONG AuthnSvc, RPC_AUTH_IDENTITY_HANDLE AuthIdentity, ULONG AuthzSvr )
{
    TRACE("%p %s %lu %lu %p %lu\n", Binding, debugstr_a((const char*)ServerPrincName),
          AuthnLevel, AuthnSvc, AuthIdentity, AuthzSvr);
    return RpcBindingSetAuthInfoExA(Binding, ServerPrincName, AuthnLevel, AuthnSvc, AuthIdentity, AuthzSvr, NULL);
}

/***********************************************************************
 *             RpcBindingSetAuthInfoW (RPCRT4.@)
 */
RPCRTAPI RPC_STATUS RPC_ENTRY
RpcBindingSetAuthInfoW( RPC_BINDING_HANDLE Binding, RPC_WSTR ServerPrincName, ULONG AuthnLevel,
                        ULONG AuthnSvc, RPC_AUTH_IDENTITY_HANDLE AuthIdentity, ULONG AuthzSvr )
{
    TRACE("%p %s %lu %lu %p %lu\n", Binding, debugstr_w(ServerPrincName),
          AuthnLevel, AuthnSvc, AuthIdentity, AuthzSvr);
    return RpcBindingSetAuthInfoExW(Binding, ServerPrincName, AuthnLevel, AuthnSvc, AuthIdentity, AuthzSvr, NULL);
}

/***********************************************************************
 *             RpcBindingSetOption (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcBindingSetOption(RPC_BINDING_HANDLE BindingHandle, ULONG Option, ULONG_PTR OptionValue)
{
    TRACE("(%p, %ld, %Id)\n", BindingHandle, Option, OptionValue);

    switch (Option)
    {
    case RPC_C_OPT_COOKIE_AUTH:
    {
        RPC_C_OPT_COOKIE_AUTH_DESCRIPTOR *cookie = (RPC_C_OPT_COOKIE_AUTH_DESCRIPTOR *)OptionValue;
        RpcBinding *binding = BindingHandle;
        int len = MultiByteToWideChar(CP_ACP, 0, cookie->Buffer, cookie->BufferSize, NULL, 0);
        WCHAR *str;

        if (!(str = malloc((len + 1) * sizeof(WCHAR)))) return RPC_S_OUT_OF_MEMORY;
        MultiByteToWideChar(CP_ACP, 0, cookie->Buffer, cookie->BufferSize, str, len);
        str[len] = 0;
        free(binding->CookieAuth);
        binding->CookieAuth = str;
        break;
    }
    default:
        FIXME("option %lu not supported\n", Option);
        break;
    }
    return RPC_S_OK;
}

/***********************************************************************
 *             I_RpcBindingInqLocalClientPID (RPCRT4.@)
 */

RPC_STATUS WINAPI I_RpcBindingInqLocalClientPID(RPC_BINDING_HANDLE ClientBinding, ULONG *ClientPID)
{
    RpcConnection *connection = NULL;
    RpcBinding *binding;

    TRACE("%p %p\n", ClientBinding, ClientPID);

    binding = ClientBinding ? ClientBinding : RPCRT4_GetThreadCurrentCallHandle();
    if (!binding)
        return RPC_S_NO_CALL_ACTIVE;

    connection = binding->FromConn;
    if (!connection->ops->inquire_client_pid)
        return RPC_S_INVALID_BINDING;

    return connection->ops->inquire_client_pid(connection, ClientPID);
}

/***********************************************************************
 *             I_RpcOpenClientProcess (RPCRT4.@)
 *
 * Opens the process of a local RPC client (Windows 8 and later). Chrome's elevation
 * service imports it, and fails to load without it.
 */
RPC_STATUS WINAPI I_RpcOpenClientProcess(RPC_BINDING_HANDLE ClientBinding, ULONG DesiredAccess, void **ClientProcess)
{
    ULONG pid;
    RPC_STATUS status;
    HANDLE process;

    TRACE("%p %#lx %p\n", ClientBinding, DesiredAccess, ClientProcess);

    if (!ClientProcess)
        return RPC_S_INVALID_ARG;
    *ClientProcess = NULL;

    status = I_RpcBindingInqLocalClientPID(ClientBinding, &pid);
    if (status != RPC_S_OK)
        return status;

    process = OpenProcess(DesiredAccess, FALSE, pid);
    if (!process)
        return GetLastError() == ERROR_ACCESS_DENIED ? ERROR_ACCESS_DENIED : RPC_S_SERVER_UNAVAILABLE;

    *ClientProcess = process;
    return RPC_S_OK;
}
