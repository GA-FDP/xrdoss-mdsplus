#pragma once

#include <XrdAcc/XrdAccAuthorize.hh>

namespace fdp {

// Wraps another authorizer and refuses a rename unless the caller may also
// delete the source. The WLCG storage.create scope grants AOP_Rename on every
// path it covers (XrdSciTokensAccess.cc:953), so a create-only token could move
// an existing file to a new name -- an overwrite in effect. storage.modify grants
// delete, so admin tokens keep rename.
class NoRenameAuthz : public XrdAccAuthorize {
public:
    explicit NoRenameAuthz(XrdAccAuthorize *prev) : prev_(prev) {}

    XrdAccPrivs Access(const XrdSecEntity *entity, const char *path,
                       const Access_Operation oper, XrdOucEnv *env = 0) override;

    int Audit(const int accok, const XrdSecEntity *entity, const char *path,
              const Access_Operation oper, XrdOucEnv *env = 0) override {
        return prev_->Audit(accok, entity, path, oper, env);
    }

    int Test(const XrdAccPrivs priv, const Access_Operation oper) override {
        return prev_->Test(priv, oper);
    }

private:
    XrdAccAuthorize *prev_;
};

}  // namespace fdp
