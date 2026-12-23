//! draw.wgsl in the languages of the platforms that build their shaders ahead: `shaders <draw.wgsl> <out dir>`.
//! Metal's comes as screen.metal and strip.metal (draw.wgsl's STRIP off and on), at the slots gpu_metal.m binds.
use naga::back::{hlsl, msl, spv};
use naga::proc::{BoundsCheckPolicies, BoundsCheckPolicy};
use naga::valid::{Capabilities, ValidationFlags, Validator};
use naga::ResourceBinding;

fn slots() -> msl::EntryPointResources {
    let mut r = msl::EntryPointResources { sizes_buffer: Some(7), ..Default::default() };
    let mut put = |group, binding, to| r.resources.insert(ResourceBinding { group, binding }, to);
    for b in 0..6u8 { put(0, b as u32, msl::BindTarget { buffer: Some(b), ..Default::default() }); }
    put(0, 6, msl::BindTarget { sampler: Some(msl::BindSamplerTarget::Resource(0)), ..Default::default() });
    for t in 0..3u8 { put(1, t as u32, msl::BindTarget { texture: Some(t), ..Default::default() }); }
    put(1, 3, msl::BindTarget { buffer: Some(6), ..Default::default() });
    r
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let source = std::fs::read_to_string(&args[1]).unwrap();
    let write = |name: &str, bytes: &[u8]| std::fs::write(format!("{}/{name}", args[2]), bytes).unwrap();
    let whole = naga::front::wgsl::parse_str(&source).unwrap_or_else(|e| panic!("{}", e.emit_to_string(&source)));
    let check = |m: &naga::Module| Validator::new(ValidationFlags::all(), Capabilities::all()).validate(m).unwrap_or_else(|e| panic!("{e:?}"));
    let info = check(&whole);
    for (name, strip) in [("screen", 0.0), ("strip", 1.0)] {
        let consts = [("STRIP".to_string(), strip)].into_iter().collect();
        let (m, info) = naga::back::pipeline_constants::process_overrides(&whole, &info, None, &consts).unwrap();
        let free = BoundsCheckPolicies { index: BoundsCheckPolicy::Unchecked, buffer: BoundsCheckPolicy::Unchecked, image_load: BoundsCheckPolicy::Unchecked, binding_array: BoundsCheckPolicy::Unchecked };
        let options = msl::Options {
            lang_version: (3, 0), fake_missing_bindings: false, bounds_check_policies: free, force_loop_bounding: false,
            per_entry_point_map: m.entry_points.iter().map(|e| (e.name.clone(), slots())).collect(), ..Default::default()
        };
        let (text, told) = msl::write_string(&m, &info, &options, &Default::default()).unwrap();
        for (e, name) in m.entry_points.iter().zip(&told.entry_point_names) { assert_eq!(name.as_ref().unwrap(), &e.name); }
        write(&format!("{name}.metal"), text.as_bytes());
        // what Windows and Vulkan would take, to show the source reaches them
        let mut text = String::new();
        hlsl::Writer::new(&mut text, &hlsl::Options::default(), &hlsl::PipelineOptions::default()).write(&m, &info, None).unwrap();
        write(&format!("{name}.hlsl"), text.as_bytes());
        let words = spv::write_vec(&m, &info, &spv::Options::default(), None).unwrap();
        write(&format!("{name}.spv"), &words.iter().flat_map(|w| w.to_le_bytes()).collect::<Vec<_>>());
    }
}
