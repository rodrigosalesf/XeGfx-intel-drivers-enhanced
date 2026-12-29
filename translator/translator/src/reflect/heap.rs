// SPDX-License-Identifier: LGPL-3.0-or-later
use super::*;
use crate::spirv_module::Operand;
use spirv::{Decoration, Op};

/// Set 2 holds shared descriptor arrays. Multiple SPIR-V image types can
/// address the same Vulkan binding, so one shape per binding is insufficient.
#[derive(Clone, Debug, PartialEq, Eq)]
#[cfg_attr(feature = "serde", derive(serde::Serialize, serde::Deserialize))]
pub struct DescriptorHeap {
    pub location: DescriptorLocation,
    pub views: Vec<TextureShape>,
}

pub(super) fn heap_capacity(binding: u32) -> Option<u32> {
    match binding {
        BINDLESS_SAMPLER_BINDING => Some(BINDLESS_SAMPLER_SLOTS),
        BINDLESS_HEAP_BINDING
        | BINDLESS_STORAGE_BINDING
        | BINDLESS_UTEXEL_BINDING
        | BINDLESS_STEXEL_BINDING => Some(BINDLESS_HEAP_SLOTS),
        _ => None,
    }
}

impl ShaderReflection {
    pub(crate) fn report_descriptor_heaps(&mut self, module: &Module) -> Result<(), String> {
        self.descriptor_heaps.clear();
        let types = module
            .types_global_values
            .iter()
            .filter_map(|inst| Some((inst.result_id?, inst)))
            .collect::<crate::fxhash::HashMap<_, _>>();
        let mut heaps = std::collections::BTreeMap::<u32, DescriptorHeap>::new();
        for var in module
            .types_global_values
            .iter()
            .filter(|v| v.class.opcode == Op::Variable)
        {
            let Some(id) = var.result_id else { continue };
            if descriptor_decoration(module, id, Decoration::DescriptorSet)
                != Some(BINDLESS_HEAP_SET)
            {
                continue;
            }
            // pointee_of deliberately peels all array layers. Here the
            // runtime array is itself part of the binding contract.
            let Some(ptr) = var.result_type.and_then(|t| types.get(&t)) else {
                continue;
            };
            let Some(Operand::IdRef(element)) = ptr.operands.get(1) else {
                continue;
            };
            let Some(array) = types.get(element) else {
                continue;
            };
            if array.class.opcode != Op::TypeRuntimeArray {
                continue;
            }
            let Some(Operand::IdRef(ty)) = array.operands.first() else {
                continue;
            };
            let Some(binding) = descriptor_binding_of(module, id) else {
                continue;
            };
            let Some(count) = heap_capacity(binding) else {
                continue;
            };
            let heap = heaps.entry(binding).or_insert_with(|| DescriptorHeap {
                location: DescriptorLocation {
                    set: BINDLESS_HEAP_SET,
                    binding,
                    count,
                },
                views: Vec::new(),
            });
            if binding == BINDLESS_SAMPLER_BINDING {
                if types
                    .get(ty)
                    .is_none_or(|t| t.class.opcode != Op::TypeSampler)
                {
                    return Err("reflection: invalid sampler heap element".into());
                }
                continue;
            }
            let image =
                EmittedImage::of(&types, *ty).ok_or("reflection: invalid image heap element")?;
            let view = TextureShape {
                dimension: image.dimension,
                component: image.component,
                arrayed: image.arrayed,
                multisampled: image.multisampled,
                writable: image.writable,
                storage_format: image.storage_format,
                array_ref: false,
                array_length: None,
            };
            if !heap.views.contains(&view) {
                heap.views.push(view);
            }
        }
        self.descriptor_heaps = heaps.into_values().collect();
        Ok(())
    }
}
