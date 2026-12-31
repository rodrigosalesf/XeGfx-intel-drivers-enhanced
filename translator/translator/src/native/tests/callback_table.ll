; SPDX-License-Identifier: LGPL-3.0-or-later

target triple = "spirv-unknown-vulkan1.2"
@next_buffer = internal addrspace(2) global i32 1

define void @k(ptr %buffers) {
entry:
  call void @callback(ptr %buffers)
  ret void
}

define internal void @callback(ptr %state) {
entry:
  %alias = bitcast ptr %state to ptr
  %table = load ptr, ptr %alias, align 8
  %slot = getelementptr inbounds ptr addrspace(1), ptr %table, i64 1
  %slot_alias = bitcast ptr %slot to ptr
  %buffer = load ptr addrspace(1), ptr %slot_alias, align 8
  store i32 7, ptr addrspace(1) %buffer, align 4
  ret void
}

!air.kernel = !{!0}
!0 = !{ptr @k, !1, !2}
!1 = !{}
!2 = !{!3}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, ptr addrspace(2) @next_buffer, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_name", !"array_ref<void>", !"air.arg_name", !"buffers"}
