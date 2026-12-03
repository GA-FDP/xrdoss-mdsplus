#include "NoRenameAuthz.hh"

namespace fdp {

XrdAccPrivs NoRenameAuthz::Access(const XrdSecEntity *entity, const char *path,
                                  const Access_Operation oper, XrdOucEnv *env) {
    const XrdAccPrivs granted = prev_->Access(entity, path, oper, env);
    if (oper == AOP_Rename) {
        if (granted == XrdAccPriv_None) return XrdAccPriv_None;
        return prev_->Access(entity, path, AOP_Delete, env) == XrdAccPriv_None
                   ? XrdAccPriv_None : granted;
    }
    if (oper == AOP_Any && !(granted & XrdAccPriv_Delete)) {
        return XrdAccPrivs(granted & ~XrdAccPriv_Rename);
    }
    return granted;
}

}  // namespace fdp
