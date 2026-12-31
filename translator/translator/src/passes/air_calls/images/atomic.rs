use super::*;

pub(in crate::passes) fn lower_atomic_texture(
    ctx: &mut Ctx,
    name: &str,
    res: Option<Word>,
    rty: Option<Word>,
    args: &[Word],
) -> Result<Vec<Instruction>, String> {
    let op = name
        .strip_prefix("air.atomic_")
        .and_then(|rest| rest.split("_explicit_texture_").next())
        .ok_or_else(|| format!("unsupported texture atomic intrinsic: {name}"))?
        .to_string();
    let (dim, arrayed) = intrinsic_texture_shape(name)
        .ok_or_else(|| format!("{name}: no texture shape in the intrinsic name"))?;
    let lanes = match dim {
        Dim::Dim1D | Dim::DimBuffer => 1,
        Dim::Dim2D => 2,
        Dim::Dim3D => 3,
        _ => return Err(format!("{name}: unsupported texture atomic dimension")),
    };
    // AIR places the stored value before the address. A 2D array has a
    // separate layer before the spatial offset. The offset is absent for
    // 1D/buffer operations and for older signatures with no offset operand.
    let coord_at = if op == "store" { 2 } else { 1 };
    let after_coord = coord_at + 1 + usize::from(arrayed);
    let tail = match op.as_str() {
        "load" | "store" => 2,        // order, scope
        "compare_exchange_weak" => 5, // expected, desired, two orders, scope
        _ => 3,                       // value, order, scope
    };
    let has_offset = match args.len().checked_sub(after_coord + tail) {
        Some(0) => false,
        Some(1) if lanes > 1 => true,
        _ => return Err(format!("{name}: invalid operand count {}", args.len())),
    };
    let payload = after_coord + usize::from(has_offset);
    let shape = |id| value_result_type(ctx, id).and_then(|ty| resolve::integer_shape(ctx, ty));
    let coord_shape = shape(args[coord_at]);
    if !matches!(coord_shape, Some((16 | 32, n)) if n == lanes) {
        return Err(format!("{name}: invalid coordinate shape"));
    }
    if arrayed && !matches!(shape(args[coord_at + 1]), Some((16 | 32, 1))) {
        return Err(format!("{name}: invalid layer shape"));
    }
    if has_offset && shape(args[after_coord]) != coord_shape {
        return Err(format!("{name}: coordinate and offset shapes differ"));
    }
    if args[args.len() - 2..]
        .iter()
        .any(|&id| shape(id) != Some((32, 1)))
    {
        return Err(format!("{name}: invalid memory order or scope"));
    }
    let mut image = resolve_image_value(ctx, args[0]);
    if !image_is_storage(ctx, image) {
        image = recovered_image_for_private_operand(ctx, image, name, ImageOperandUse::Storage)
            .ok_or_else(|| format!("{name} on non-storage image id {image}"))?;
    }
    let (_, _, comp) = image_shape_or_recorded(ctx, image);
    let signed = match comp {
        crate::passes::ImageComp::Uint => false,
        crate::passes::ImageComp::Sint => true,
        crate::passes::ImageComp::Float => {
            return Err(format!("{name} requires an integer storage image"))
        }
    };
    ctx.require_runtime_storage_image_use(image, RuntimeStorageImageUse::Atomic)?;
    let image_pointer = if value_is_pointer(ctx, image) {
        image
    } else {
        value_inst(ctx, image)
            .filter(|instruction| instruction.class.opcode == Op::Load)
            .and_then(|instruction| instruction.operands.first())
            .and_then(|operand| match operand {
                Operand::IdRef(pointer) => Some(*pointer),
                _ => None,
            })
            .ok_or_else(|| format!("{name} image has no descriptor pointer"))?
    };
    let mut out = Vec::new();
    let layer = arrayed.then(|| args[coord_at + 1]);
    // Add only the spatial components. Append the array slice afterwards.
    let spatial = if has_offset {
        let (base, ty) =
            coerce_image_coord32_typed(ctx, args[coord_at], &mut out, "texture atomic coordinate")?;
        let (offset, offset_ty) =
            coerce_image_coord32_typed(ctx, args[after_coord], &mut out, "texture atomic offset")?;
        if ty != offset_ty {
            return Err(format!("{name}: coordinate and offset types differ"));
        }
        let sum = ctx.module.fresh_id();
        out.push(Instruction::new(
            Op::IAdd,
            Some(ty),
            Some(sum),
            vec![Operand::IdRef(base), Operand::IdRef(offset)],
        ));
        sum
    } else {
        args[coord_at]
    };
    let coord = build_fetch_coord(ctx, dim, arrayed, spatial, layer, &mut out)?;
    let uint = ctx.ty_uint();
    let elem = if signed { ctx.ty_sint() } else { uint };
    let lane0t =
        |ctx: &mut Ctx, out: &mut Vec<Instruction>, v4: Word, vty: Word| -> Result<Word, String> {
            if resolve::integer_shape(ctx, vty) != Some((32, 4)) {
                return Err(format!("{name} value must be a four-lane i32 vector"));
            }
            let lane_ty = vector_element_type(ctx, vty).unwrap_or(uint);
            let x = ctx.module.fresh_id();
            out.push(Instruction::new(
                Op::CompositeExtract,
                Some(lane_ty),
                Some(x),
                vec![Operand::IdRef(v4), Operand::LiteralBit32(0)],
            ));
            if lane_ty == elem {
                return Ok(x);
            }
            let c = ctx.module.fresh_id();
            out.push(Instruction::new(
                Op::Bitcast,
                Some(elem),
                Some(c),
                vec![Operand::IdRef(x)],
            ));
            Ok(c)
        };
    let lane0 = |ctx: &mut Ctx, out: &mut Vec<Instruction>, v4: Word| -> Result<Word, String> {
        let vty = value_result_type(ctx, v4).ok_or_else(|| format!("{name} value untyped"))?;
        lane0t(ctx, out, v4, vty)
    };
    let pointer_ty = ctx.ty_ptr(StorageClass::Image, elem);
    let pointer = ctx.module.fresh_id();
    let sample = ctx.const_uint(0);
    out.push(Instruction::new(
        Op::ImageTexelPointer,
        Some(pointer_ty),
        Some(pointer),
        vec![
            Operand::IdRef(image_pointer),
            Operand::IdRef(coord),
            Operand::IdRef(sample),
        ],
    ));
    let scope = ctx.const_uint(Scope::Device as u32);
    let semantics = ctx.const_uint(MemorySemantics::RELAXED.bits());
    let widen = |ctx: &mut Ctx, out: &mut Vec<Instruction>, found: Word, rty: Word, res: Word| {
        let lane_ty = vector_element_type(ctx, rty).unwrap_or(uint);
        let v = if lane_ty == elem {
            found
        } else {
            let c = ctx.module.fresh_id();
            out.push(Instruction::new(
                Op::Bitcast,
                Some(lane_ty),
                Some(c),
                vec![Operand::IdRef(found)],
            ));
            c
        };
        let undefined = ctx.module.fresh_id();
        out.push(Instruction::new(
            Op::Undef,
            Some(rty),
            Some(undefined),
            vec![],
        ));
        out.push(Instruction::new(
            Op::CompositeInsert,
            Some(rty),
            Some(res),
            vec![
                Operand::IdRef(v),
                Operand::IdRef(undefined),
                Operand::LiteralBit32(0),
            ],
        ));
    };
    match op.as_str() {
        "store" => {
            let value = lane0(ctx, &mut out, args[1])?;
            out.push(Instruction::new(
                Op::AtomicStore,
                None,
                None,
                vec![
                    Operand::IdRef(pointer),
                    Operand::IdScope(scope),
                    Operand::IdMemorySemantics(semantics),
                    Operand::IdRef(value),
                ],
            ));
        }
        "load" => {
            let res = res.ok_or_else(|| format!("{name} has no result"))?;
            let rty = rty.ok_or_else(|| format!("{name} has no result type"))?;
            let found = ctx.module.fresh_id();
            out.push(Instruction::new(
                Op::AtomicLoad,
                Some(elem),
                Some(found),
                vec![
                    Operand::IdRef(pointer),
                    Operand::IdScope(scope),
                    Operand::IdMemorySemantics(semantics),
                ],
            ));
            widen(ctx, &mut out, found, rty, res);
        }
        "compare_exchange_weak" => {
            let res = res.ok_or_else(|| format!("{name} has no result"))?;
            let rty = rty.ok_or_else(|| format!("{name} has no result type"))?;
            let expected_ptr = args[payload];
            if !value_is_pointer(ctx, expected_ptr) {
                return Err(format!("{name}: expected value must be a pointer"));
            }
            let expected_ty = value_result_type(ctx, args[payload + 1])
                .ok_or_else(|| format!("{name} desired value untyped"))?;
            let loaded = ctx.module.fresh_id();
            out.push(Instruction::new(
                Op::Load,
                Some(expected_ty),
                Some(loaded),
                vec![Operand::IdRef(expected_ptr)],
            ));
            let comparator = lane0t(ctx, &mut out, loaded, expected_ty)?;
            let desired = lane0(ctx, &mut out, args[payload + 1])?;
            let found = ctx.module.fresh_id();
            out.push(Instruction::new(
                Op::AtomicCompareExchange,
                Some(elem),
                Some(found),
                vec![
                    Operand::IdRef(pointer),
                    Operand::IdScope(scope),
                    Operand::IdMemorySemantics(semantics),
                    Operand::IdMemorySemantics(semantics),
                    Operand::IdRef(desired),
                    Operand::IdRef(comparator),
                ],
            ));
            let lane_ty = vector_element_type(ctx, expected_ty).unwrap_or(uint);
            let back = if lane_ty == elem {
                found
            } else {
                let c = ctx.module.fresh_id();
                out.push(Instruction::new(
                    Op::Bitcast,
                    Some(lane_ty),
                    Some(c),
                    vec![Operand::IdRef(found)],
                ));
                c
            };
            let updated = ctx.module.fresh_id();
            out.push(Instruction::new(
                Op::CompositeInsert,
                Some(expected_ty),
                Some(updated),
                vec![
                    Operand::IdRef(back),
                    Operand::IdRef(loaded),
                    Operand::LiteralBit32(0),
                ],
            ));
            out.push(Instruction::new(
                Op::Store,
                None,
                None,
                vec![Operand::IdRef(expected_ptr), Operand::IdRef(updated)],
            ));
            out.push(Instruction::new(
                Op::IEqual,
                Some(rty),
                Some(res),
                vec![Operand::IdRef(found), Operand::IdRef(comparator)],
            ));
        }
        _ => {
            let res = res.ok_or_else(|| format!("{name} has no result"))?;
            let rty = rty.ok_or_else(|| format!("{name} has no result type"))?;
            let opcode = match (op.as_str(), signed) {
                ("fetch_add", _) => Op::AtomicIAdd,
                ("fetch_sub", _) => Op::AtomicISub,
                ("fetch_and", _) => Op::AtomicAnd,
                ("fetch_or", _) => Op::AtomicOr,
                ("fetch_xor", _) => Op::AtomicXor,
                ("fetch_min", true) => Op::AtomicSMin,
                ("fetch_min", false) => Op::AtomicUMin,
                ("fetch_max", true) => Op::AtomicSMax,
                ("fetch_max", false) => Op::AtomicUMax,
                ("exchange", _) => Op::AtomicExchange,
                _ => {
                    return Err(format!(
                        "unsupported texture atomic operation `{op}`: {name}"
                    ))
                }
            };
            let value = lane0(ctx, &mut out, args[payload])?;
            let found = ctx.module.fresh_id();
            out.push(Instruction::new(
                opcode,
                Some(elem),
                Some(found),
                vec![
                    Operand::IdRef(pointer),
                    Operand::IdScope(scope),
                    Operand::IdMemorySemantics(semantics),
                    Operand::IdRef(value),
                ],
            ));
            widen(ctx, &mut out, found, rty, res);
        }
    }
    Ok(out)
}
