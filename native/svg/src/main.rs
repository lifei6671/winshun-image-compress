use oxvg_path::{Path, geometry::Tolerance, parser::Parse};
use resvg::{
    tiny_skia::{Pixmap, Transform},
    usvg::{
        self,
        roxmltree::{Document, ParsingOptions},
    },
};
use std::{
    collections::HashMap,
    io::{self, Read, Write},
};

type Result<T> = std::result::Result<T, &'static str>;
const SVG_NS: &str = "http://www.w3.org/2000/svg";
const PROTECTED: &str = "SVG 含动画、脚本、外部引用或不支持的嵌入内容";

fn parse(xml: &str) -> Result<Document<'_>> {
    let doc = Document::parse_with_options(
        xml,
        ParsingOptions {
            // Permit legacy SVG PUBLIC declarations. Never expand custom entities.
            allow_dtd: !xml.contains("<!ENTITY"),
            nodes_limit: 1_000_000,
            ..Default::default()
        },
    )
    .map_err(|_| "SVG XML 无效、过于复杂或含自定义实体")?;
    let tag = doc.root_element().tag_name();
    if tag.name() != "svg" || !matches!(tag.namespace(), None | Some(SVG_NS)) {
        return Err("文件不是 SVG");
    }
    Ok(doc)
}

fn external_css(css: &str) -> bool {
    let css = css.to_ascii_lowercase();
    css.contains("@import")
        || css.contains("@keyframes")
        || css.contains("animation:")
        || css.contains("animation-")
        || css.split("url(").skip(1).any(|value| {
            !value
                .trim_start()
                .trim_start_matches(['\'', '"'])
                .starts_with('#')
        })
}

fn protected(doc: &Document) -> bool {
    doc.descendants().any(|node| {
        let tag = node.tag_name().name();
        node.is_pi()
            || matches!(
                tag,
                "script"
                    | "foreignObject"
                    | "image"
                    | "feImage"
                    | "set"
                    | "discard"
                    | "audio"
                    | "video"
                    | "iframe"
                    | "canvas"
                    | "handler"
            )
            || tag.starts_with("animate")
            || (tag == "style"
                && node
                    .children()
                    .any(|n| n.is_text() && external_css(n.text().unwrap_or(""))))
            || node.attributes().any(|a| {
                let name = a.name();
                name.starts_with("on")
                    || (name == "href" && !a.value().trim().starts_with('#'))
                    || (name != "d" && external_css(a.value()))
            })
    })
}

// Apply edits to original byte ranges. Never reserialize XML text, namespaces,
// references or metadata. Ignore formatting whitespace only in graphics containers.
fn compact(xml: &str, doc: &Document, mode: &str) -> String {
    let mut out = String::with_capacity(xml.len());
    let mut pos = 0;
    let mut replace = |range: std::ops::Range<usize>, value: &str| {
        out.push_str(&xml[pos..range.start]);
        out.push_str(value);
        pos = range.end;
    };
    let paths = mode != "lossless" && !doc.descendants().any(|n| n.tag_name().name() == "style");
    let mut gradients = HashMap::new();
    let mut skip_until = 0;
    for n in doc.descendants() {
        if n.range().start < skip_until {
            continue;
        }
        if n.is_text()
            && matches!(
                n.parent_element().map(|p| p.tag_name().name()),
                Some(
                    "svg"
                        | "g"
                        | "defs"
                        | "symbol"
                        | "clipPath"
                        | "mask"
                        | "pattern"
                        | "marker"
                        | "linearGradient"
                        | "radialGradient"
                        | "filter"
                )
            )
            && xml[n.range()].trim().is_empty()
        {
            replace(n.range(), "");
        } else if n.is_comment() && mode != "lossless" {
            let comment = n.text().unwrap_or("").to_lowercase();
            if !["copyright", "license", "©", "!", "spdx"]
                .iter()
                .any(|s| comment.contains(s))
            {
                replace(n.range(), "");
            }
        } else if paths && n.is_element() && matches!(n.tag_name().namespace(), None | Some(SVG_NS))
        {
            // Share identical gradient stops in the same container. Keep both
            // public IDs, and skip gradients with extra attributes or named stops.
            let tag = n.tag_name().name();
            if matches!(tag, "linearGradient" | "radialGradient")
                && n.attributes().len() == 1
                && let Some(id) = n.attribute("id")
                && !id.is_empty()
                && id
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_-".contains(&b))
                && let (Some(first), Some(last)) = (n.first_element_child(), n.last_element_child())
                && n.children().all(|c| {
                    (c.is_text() && c.text().unwrap_or("").trim().is_empty())
                        || (c.tag_name().name() == "stop"
                            && !c.has_children()
                            && !c.has_attribute("id"))
                })
            {
                let stops = &xml[first.range().start..last.range().end];
                let original = gradients.entry((n.parent(), tag, stops)).or_insert(id);
                if *original != id {
                    replace(
                        n.range(),
                        &format!("<{tag} id=\"{id}\" href=\"#{original}\"/>"),
                    );
                    skip_until = n.range().end;
                    continue;
                }
            }
            for attr in n.attributes().filter(|a| a.namespace().is_none()) {
                let value = attr.value();
                let short = match attr.name() {
                    "d" if n.tag_name().name() == "path" => {
                        let Ok(mut path) = Path::parse_string(value) else {
                            continue;
                        };
                        if mode == "extreme" {
                            path.round(
                                Tolerance {
                                    precision: 2,
                                    ..Default::default()
                                }
                                .precision(),
                            );
                        }
                        path.to_string()
                    }
                    "fill" | "stroke" | "stop-color"
                        if value.len() == 7
                            && value.starts_with('#')
                            && value.as_bytes()[1..]
                                .chunks_exact(2)
                                .all(|c| c[0].is_ascii_hexdigit() && c[0] == c[1]) =>
                    {
                        format!("#{}{}{}", &value[1..2], &value[3..4], &value[5..6])
                    }
                    _ => continue,
                };
                if short.len() < value.len() {
                    replace(attr.range_value(), &short);
                }
            }
        }
    }
    out.push_str(&xml[pos..]);
    out
}

fn render(tree: &usvg::Tree, w: u32, h: u32) -> Result<Pixmap> {
    if w == 0 || h == 0 || w > 32768 || h > 32768 || u64::from(w) * u64::from(h) > 36_000_000 {
        return Err("SVG 输出尺寸应在 1 至 32768 像素之间，总像素不超过 3600 万");
    }
    let mut image = Pixmap::new(w, h).ok_or("无法创建 SVG 画布")?;
    let (sw, sh) = (tree.size().width(), tree.size().height());
    let scale = (w as f32 / sw).min(h as f32 / sh);
    let transform = Transform::from_row(
        scale,
        0.,
        0.,
        scale,
        (w as f32 - sw * scale) / 2.,
        (h as f32 - sh * scale) / 2.,
    );
    resvg::render(tree, transform, &mut image.as_mut());
    // Geometry outside the root viewport must not leak into letterbox margins.
    let x = ((w as f32 - sw * scale) / 2.).max(0.) as usize;
    let y = ((h as f32 - sh * scale) / 2.).max(0.) as usize;
    if x > 0 || y > 0 {
        for (i, row) in image
            .data_mut()
            .chunks_exact_mut(w as usize * 4)
            .enumerate()
        {
            if i < y || i >= h as usize - y {
                row.fill(0);
            } else {
                row[..4 * x].fill(0);
                row[4 * (w as usize - x)..].fill(0);
            }
        }
    }
    Ok(image)
}

fn equivalent(before: &usvg::Tree, after: &usvg::Tree, extreme: bool) -> Result<bool> {
    let size = before.size();
    if size != after.size() {
        return Ok(false);
    }
    for edge in [256., 1024.] {
        let scale = edge / size.width().max(size.height());
        let w = (size.width() * scale).round().max(1.) as u32;
        let h = (size.height() * scale).round().max(1.) as u32;
        let a = render(before, w, h)?;
        let b = render(after, w, h)?;
        if a == b {
            continue;
        }
        if !extreme {
            return Ok(false);
        }
        let mut sum = 0u64;
        for (x, y) in a.data().iter().zip(b.data()) {
            let delta = x.abs_diff(*y);
            if delta > 12 {
                return Ok(false);
            }
            sum += u64::from(delta);
        }
        if sum * 10 > a.data().len() as u64 {
            return Ok(false);
        }
    }
    Ok(true)
}

fn run() -> Result<()> {
    let mut args = std::env::args().skip(1);
    let action = args.next().ok_or("缺少 SVG 操作")?;
    let mut xml = String::new();
    io::stdin()
        .read_to_string(&mut xml)
        .map_err(|_| "请使用 UTF-8 编码的 SVG")?;
    let doc = parse(&xml)?;
    let mut output = io::stdout().lock();
    if protected(&doc) {
        if action == "optimize" {
            return output.write_all(b"P").map_err(|_| "无法返回 SVG 状态");
        }
        return Err(PROTECTED);
    }
    let fonts = usvg::FontdbResolver::system();
    let resolvers = usvg::Resolvers {
        font: &fonts,
        image_href: usvg::ImageHrefResolver {
            resolve_data: Box::new(|_, _, _, _| None),
            resolve_string: Box::new(|_, _, _| None),
        },
    };
    let load = |doc: &Document| {
        usvg::Tree::from_xmltree(doc, &usvg::Options::default(), &resolvers)
            .map_err(|_| "SVG 尺寸或绘图内容无效")
    };
    let tree = load(&doc)?;
    if action == "optimize" {
        let mode = args.next().ok_or("缺少 SVG 压缩方式")?;
        let strategies: &[&str] = match mode.as_str() {
            "lossless" => &["lossless"],
            "extreme" => &["extreme", "smart", "lossless"],
            _ => &["smart", "lossless"],
        };
        for &strategy in strategies {
            let candidate = compact(&xml, &doc, strategy);
            if candidate.len() < xml.len()
                && let Ok(doc) = parse(&candidate)
                && let Ok(after) = load(&doc)
                && equivalent(&tree, &after, strategy == "extreme")?
            {
                return output
                    .write_all(candidate.as_bytes())
                    .map_err(|_| "无法写入 SVG");
            }
        }
        return output.write_all(b"S").map_err(|_| "无法返回 SVG 状态");
    }
    let mut number = || {
        args.next()
            .and_then(|arg| arg.parse::<u32>().ok())
            .ok_or("SVG 尺寸无效")
    };
    let (scale, mut w, mut h) = (number()?, number()?, number()?);
    let (sw, sh) = (tree.size().width(), tree.size().height());
    let pixels = |n: f32| n.round().max(1.) as u32;
    match (w, h) {
        (0, 0) => {
            w = pixels(sw * scale as f32);
            h = pixels(sh * scale as f32);
        }
        (0, _) => w = pixels(h as f32 * sw / sh),
        (_, 0) => h = pixels(w as f32 * sh / sw),
        _ => {}
    }
    let image = render(&tree, w, h)?;
    // Little-endian dimensions followed by tightly packed premultiplied RGBA.
    output
        .write_all(&w.to_le_bytes())
        .and_then(|_| output.write_all(&h.to_le_bytes()))
        .and_then(|_| output.write_all(image.data()))
        .map_err(|_| "无法写入 SVG 像素")
}

fn main() {
    if let Err(error) = run() {
        eprintln!("{error}");
        std::process::exit(1);
    }
}
