#pragma once
// Additive extension to core::Frontend (the contract in frontend.h is unchanged). A front end may additionally
// inherit SelectionHost so Assistant can update its selection state (e.g. consume it when a recording starts).
// Front ends that don't implement it still work; the selection then just isn't cleared when a reply is used.
namespace vc::core {

class SelectionHost {
public:
    virtual ~SelectionHost() = default;
    virtual void set_selected_card(int id) = 0;  // 0 = none
};

}  // namespace vc::core
