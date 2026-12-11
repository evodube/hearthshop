// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Icons.h"

#include "EspIds.h"
#include "Placement.h"

#include <d3dcompiler.h>

namespace Icons
{
	namespace
	{
		constexpr UINT kSize = 320;  // drawn this big, shown smaller (smooth edges)

		enum class St
		{
			Wanted,
			Loaded,
			Done,
			Failed
		};
		struct Entry
		{
			St                                     st = St::Wanted;
			RE::NiPointer<RE::NiNode>              node;
			std::chrono::steady_clock::time_point  loadedAt{};
			ID3D11ShaderResourceView*              srv = nullptr;
			bool                                   release = false;  // drawn: the model can go (on the game's thread)
			bool                                   file = false;     // its pixels to the saver once drawn (a page's picture)
			std::int64_t                           order = 0;        // (loaded lowest first: what's on screen ahead of the rest)
			bool                                   posed = false;    // drawn turned as it stands (a door made lying down)
			bool                                   faced = false;    // (a catalog piece: turned to face +Y, the camera's side)
			RE::NiMatrix3                          pose;
		};
		std::int64_t g_seq = 0;    // (the next asked for goes after the rest)
		std::int64_t g_front = 0;  // (the next hurried goes ahead of all)
		void (*g_saver)(RE::FormID, std::vector<std::uint8_t>&&, unsigned, unsigned) = nullptr;

		// a drawn picture's pixels, read back (BGRA, straight alpha: the drawing's alpha is 1 where the model is)
		bool ReadPixels(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, ID3D11ShaderResourceView* a_srv, std::vector<std::uint8_t>& a_out, unsigned& a_w, unsigned& a_h)
		{
			ID3D11Resource* res = nullptr;
			a_srv->GetResource(&res);
			if (!res) {
				return false;
			}
			ID3D11Texture2D* tex = nullptr;
			res->QueryInterface(IID_PPV_ARGS(&tex));
			res->Release();
			if (!tex) {
				return false;
			}
			D3D11_TEXTURE2D_DESC d{};
			tex->GetDesc(&d);
			d.Usage = D3D11_USAGE_STAGING;
			d.BindFlags = 0;
			d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			d.MiscFlags = 0;
			ID3D11Texture2D* st = nullptr;
			bool             ok = false;
			if (SUCCEEDED(a_dev->CreateTexture2D(&d, nullptr, &st)) && st) {
				a_ctx->CopyResource(st, tex);
				D3D11_MAPPED_SUBRESOURCE m{};
				if (SUCCEEDED(a_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
					a_w = d.Width;
					a_h = d.Height;
					a_out.resize(static_cast<std::size_t>(a_w) * a_h * 4);
					for (unsigned y = 0; y < a_h; ++y) {
						const auto* in = static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch;
						auto*       out = a_out.data() + static_cast<std::size_t>(y) * a_w * 4;
						for (unsigned x = 0; x < a_w; ++x) {
							out[x * 4 + 0] = in[x * 4 + 2];
							out[x * 4 + 1] = in[x * 4 + 1];
							out[x * 4 + 2] = in[x * 4 + 0];
							out[x * 4 + 3] = in[x * 4 + 3];
						}
					}
					a_ctx->Unmap(st, 0);
					ok = true;
				}
				st->Release();
			}
			tex->Release();
			return ok;
		}
		std::mutex                 g_mtx;
		std::map<RE::FormID, Entry> g_e;

		// ---- the drawing kit (made once)
		ID3D11VertexShader* g_vs = nullptr;
		ID3D11PixelShader*  g_ps = nullptr;
		ID3D11InputLayout*  g_il = nullptr;
		ID3D11SamplerState* g_smp = nullptr;
		ID3D11RasterizerState*   g_rs = nullptr;
		ID3D11DepthStencilState* g_dss = nullptr;
		ID3D11BlendState*        g_bs = nullptr;
		ID3D11Buffer*            g_cb = nullptr;
		bool                     g_kitFailed = false;

		struct V
		{
			float x, y, z;     // where on the picture (-1..1, -1..1, depth 0..1)
			float nx, ny, nz;  // facing (seen from the camera)
			float u, v;
		};
		struct Mesh
		{
			std::vector<V>             v;
			std::vector<std::uint16_t> i;
			ID3D11ShaderResourceView*  tex = nullptr;
			bool                       cutout = false;  // alpha-tested (leaves, cloth edges)
		};
		struct Raw
		{
			std::vector<RE::NiPoint3>  p, n;
			std::vector<float>         uv;
			std::vector<std::uint16_t> i;
			ID3D11ShaderResourceView*  tex = nullptr;
			bool                       cutout = false;
			bool                       texPending = false;
		};

		const char* kHlsl = R"(
cbuffer C : register(b0) { float4 opt; };  // x: textured, y: cut-out
Texture2D    t0 : register(t0);
SamplerState s0 : register(s0);
struct VI { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; };
struct VO { float4 p : SV_POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; };
VO vs(VI i) { VO o; o.p = float4(i.p.x, i.p.y, i.p.z, 1.0); o.n = i.n; o.uv = i.uv; return o; }
float4 ps(VO i, bool front : SV_IsFrontFace) : SV_TARGET {
	float4 c = opt.x > 0.5 ? t0.Sample(s0, i.uv) : float4(0.62, 0.58, 0.52, 1.0);
	if (opt.y > 0.5 && c.a < 0.35) discard;
	float3 n = normalize(i.n);
	float3 l = normalize(float3(-0.45, 0.65, -0.62));
	float  d = abs(dot(n, l));
	float  rim = saturate(1.0 - abs(n.z)) * 0.12;
	float3 rgb = c.rgb * (0.42 + 0.78 * d) + rim;
	return float4(saturate(rgb), 1.0);
}
)";

		bool MakeKit(ID3D11Device* a_dev)
		{
			if (g_vs || g_kitFailed) {
				return !g_kitFailed;
			}
			ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
			if (FAILED(D3DCompile(kHlsl, std::strlen(kHlsl), nullptr, nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vsb, &err)) ||
				FAILED(D3DCompile(kHlsl, std::strlen(kHlsl), nullptr, nullptr, nullptr, "ps", "ps_4_0", 0, 0, &psb, &err))) {
				spdlog::error("Icons: the shader didn't compile: {}", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
				if (err) {
					err->Release();
				}
				if (vsb) {
					vsb->Release();
				}
				g_kitFailed = true;
				return false;
			}
			a_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &g_vs);
			a_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &g_ps);
			const D3D11_INPUT_ELEMENT_DESC il[] = {
				{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			};
			a_dev->CreateInputLayout(il, 3, vsb->GetBufferPointer(), vsb->GetBufferSize(), &g_il);
			vsb->Release();
			psb->Release();
			D3D11_SAMPLER_DESC sd{};
			sd.Filter = D3D11_FILTER_ANISOTROPIC;
			sd.MaxAnisotropy = 8;
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			a_dev->CreateSamplerState(&sd, &g_smp);
			D3D11_RASTERIZER_DESC rd{};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.DepthClipEnable = TRUE;
			a_dev->CreateRasterizerState(&rd, &g_rs);
			D3D11_DEPTH_STENCIL_DESC dd{};
			dd.DepthEnable = TRUE;
			dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			dd.DepthFunc = D3D11_COMPARISON_LESS;
			a_dev->CreateDepthStencilState(&dd, &g_dss);
			D3D11_BLEND_DESC bd{};
			bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			a_dev->CreateBlendState(&bd, &g_bs);
			D3D11_BUFFER_DESC cd{};
			cd.ByteWidth = 16;
			cd.Usage = D3D11_USAGE_DEFAULT;
			cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			a_dev->CreateBuffer(&cd, nullptr, &g_cb);
			g_kitFailed = !(g_vs && g_ps && g_il && g_smp && g_rs && g_dss && g_bs && g_cb);
			if (g_kitFailed) {
				spdlog::error("Icons: couldn't make what's needed to draw the pictures");
			}
			return !g_kitFailed;
		}

		float Half(std::uint16_t h)
		{
			const std::uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1F, m = h & 0x3FF;
			float               f;
			if (e == 0) {
				f = std::ldexp(static_cast<float>(m), -24);
			} else if (e == 31) {
				f = m ? 0.0f : 65504.0f;
			} else {
				f = std::ldexp(static_cast<float>(m | 0x400), static_cast<int>(e) - 25);
			}
			return s ? -f : f;
		}

		// a buffer's bytes, read back from the graphics card (when the game kept no copy of its own)
		bool ReadBack(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, ID3D11Buffer* a_buf, std::vector<std::uint8_t>& a_out)
		{
			if (!a_buf) {
				return false;
			}
			D3D11_BUFFER_DESC d{};
			a_buf->GetDesc(&d);
			d.Usage = D3D11_USAGE_STAGING;
			d.BindFlags = 0;
			d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			d.MiscFlags = 0;
			d.StructureByteStride = 0;
			ID3D11Buffer* st = nullptr;
			if (FAILED(a_dev->CreateBuffer(&d, nullptr, &st)) || !st) {
				return false;
			}
			a_ctx->CopyResource(st, a_buf);
			D3D11_MAPPED_SUBRESOURCE m{};
			bool ok = false;
			if (SUCCEEDED(a_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
				a_out.assign(static_cast<const std::uint8_t*>(m.pData), static_cast<const std::uint8_t*>(m.pData) + d.ByteWidth);
				a_ctx->Unmap(st, 0);
				ok = true;
			}
			st->Release();
			return ok;
		}

		bool Skip(const RE::NiAVObject* a_o)
		{
			const char* n = a_o->name.c_str();
			if (!n) {
				return false;
			}
			std::string s(n);
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			// (an editor's marker, a collision shape: not drawn. By name: one starting "marker", or "editormarker" in it.
			// Any name with "marker" in it had been left out, and the crafting stations' models are named for their
			// furniture markers (SmelterMarker, BlacksmithForgeMarker, TanningRackMarker, OvenMarker): nothing was drawn)
			return s.rfind("marker", 0) == 0 || s.find("editormarker") != std::string::npos || s.find("collision") != std::string::npos;
		}

		// A skinned shape's vertices posed by its bones as they rest in the model: for each vertex (its index in the
		// shared buffer) its bones and weights, and for each of the skin's bones (its place in the model, every node
		// above it to the model's top) x (skin to bone). Left empty when the skin doesn't say (no weights kept): the
		// shape is then drawn as it was made.
		// A catalog piece's model drawn as the game shows it placed: the reference's own turn and place replace its top
		// node's (the Solitude barred door's model stands only by its top node's quarter turn, which the game drops: it
		// lies flat, and its picture had stood). Goods keep theirs, as they've always been drawn
		const RE::NiAVObject* g_dropRoot = nullptr;

		void SkinPose(RE::NiSkinInstance* a_inst, RE::NiSkinPartition* a_skin, int a_nv, std::vector<std::vector<std::pair<int, float>>>& a_vb,
			std::vector<RE::NiTransform>& a_xf)
		{
			a_vb.clear();
			a_xf.clear();
			auto* data = a_inst ? a_inst->skinData.get() : nullptr;
			if (!data || !a_inst->bones || a_nv <= 0) {
				return;
			}
			const std::uint32_t nb = data->GetBoneCount();
			if (nb == 0 || nb > 512) {
				return;
			}
			a_xf.resize(nb);
			for (std::uint32_t i = 0; i < nb; ++i) {
				const RE::NiAVObject* bone = a_inst->bones[i];
				if (!bone) {
					a_xf.clear();
					return;
				}
				RE::NiTransform t = bone == g_dropRoot ? RE::NiTransform() : bone->local;
				int             up = 0;
				for (const RE::NiAVObject* p = bone->parent; p && p != g_dropRoot && up < 32; p = p->parent, ++up) {
					t = p->local * t;
				}
				a_xf[i] = t * data->GetBoneDataSkinToBone(i);
			}
			a_vb.resize(static_cast<std::size_t>(a_nv));
			for (std::uint32_t k = 0; k < a_skin->numPartitions; ++k) {
				const auto& part = a_skin->partitions[k];
				if (!part.bones || !part.weights || !part.bonePalette || part.bonesPerVertex == 0) {
					a_vb.clear();
					return;
				}
				for (std::uint32_t v = 0; v < part.vertices; ++v) {
					const std::uint32_t g = part.vertexMap ? part.vertexMap[v] : v;
					if (g >= static_cast<std::uint32_t>(a_nv)) {
						continue;
					}
					for (std::uint32_t j = 0; j < part.bonesPerVertex; ++j) {
						const float         wt = part.weights[v * part.bonesPerVertex + j];
						const std::uint32_t pb = part.bonePalette[v * part.bonesPerVertex + j];
						if (wt <= 0.0f || pb >= part.numBones || part.bones[pb] >= nb) {
							continue;
						}
						a_vb[g].emplace_back(static_cast<int>(part.bones[pb]), wt);
					}
				}
			}
			for (auto& vb : a_vb) {
				float sum = 0.0f;
				for (const auto& e : vb) {
					sum += e.second;
				}
				for (auto& e : vb) {
					e.second /= (sum > 0.0f ? sum : 1.0f);
				}
			}
		}

		void Collect(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, RE::NiAVObject* a_o, const RE::NiTransform& a_parent, std::vector<Raw>& a_out,
			int a_depth)
		{
			if (!a_o || a_depth > 24 || a_o->GetFlags().all(RE::NiAVObject::Flag::kHidden) || (a_depth > 0 && Skip(a_o))) {
				return;
			}
			const RE::NiTransform w = a_o == g_dropRoot ? a_parent : a_parent * a_o->local;
			if (auto* node = a_o->AsNode()) {
				for (auto& c : node->GetChildren()) {
					Collect(a_dev, a_ctx, c.get(), w, a_out, a_depth + 1);
				}
				return;
			}
			auto* g = a_o->AsGeometry();
			auto* tri = a_o->AsTriShape();
			if (!g || !tri || a_o->AsDynamicTriShape()) {
				return;
			}
			auto& rd = g->GetGeometryRuntimeData();
			auto* ts = rd.rendererData;
			// A skinned shape (a pheasant's or a chicken's breast: made as a dead animal's part; an animated banner's
			// cloth) keeps its vertices with its skin: all its pieces share one buffer (the first's), each with its own
			// triangles. Drawn posed by its bones as they rest in the model (SkinPose); as it was made, a banner's cloth
			// lay at a slant across where it hangs
			RE::NiSkinPartition*       skin = nullptr;
			std::vector<std::uint16_t> skinTris;
			if (rd.skinInstance) {
				skin = rd.skinInstance->skinPartition.get();
				if (!skin || skin->numPartitions == 0 || !skin->partitions[0].buffData) {
					return;
				}
				ts = skin->partitions[0].buffData;
				for (std::uint32_t k = 0; k < skin->numPartitions; ++k) {
					const auto& part = skin->partitions[k];
					if (!part.triList) {
						continue;
					}
					skinTris.insert(skinTris.end(), part.triList, part.triList + static_cast<std::size_t>(part.triangles) * 3);
				}
				if (skinTris.empty()) {
					return;
				}
			}
			if (!ts) {
				return;
			}
			auto* light = ::netimmerse_cast<RE::BSLightingShaderProperty*>(rd.shaderProperty.get());
			if (!light) {
				return;  // (glows, water: the solid parts only)
			}
			if (light->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kRefraction)) {
				return;  // (a fire's heat shimmer: a card that bends what's behind it, its "colour" a normal map, drawn purple)
			}
			const auto& tr = tri->GetTrishapeRuntimeData();
			const int   nv = skin ? static_cast<int>(skin->vertexCount) : tr.vertexCount;
			const int   nt = skin ? static_cast<int>(skinTris.size() / 3) : tr.triangleCount;
			const auto  desc = skin ? skin->partitions[0].vertexDesc : ts->vertexDesc;
			std::uint64_t       bits = 0;
			std::memcpy(&bits, &desc, sizeof bits);  // (its size in 4-byte steps, in the low bits)
			const std::uint32_t stride = static_cast<std::uint32_t>(bits & 0xF) * 4;
			if (nv <= 0 || nt <= 0 || stride == 0 || !desc.HasFlag(RE::BSGraphics::Vertex::VF_VERTEX)) {
				return;
			}
			// the vertices and the triangles: the game's own copy, or read back from the card
			// what the graphics card draws (the game's in-memory copy isn't laid out the same, or isn't kept)
			std::vector<std::uint8_t> vb, ib;
			const std::uint8_t*       vdata = nullptr;
			const std::uint16_t*      idata = nullptr;
			bool                      fromCard = false;
			if (skin) {
				// (its triangles from the skin's own lists; its vertices from the card, or the game's copy)
				idata = skinTris.data();
				if (ReadBack(a_dev, a_ctx, reinterpret_cast<ID3D11Buffer*>(ts->vertexBuffer), vb) && vb.size() >= static_cast<std::size_t>(nv) * stride) {
					vdata = vb.data();
					fromCard = true;
				} else if (ts->rawVertexData) {
					vdata = ts->rawVertexData;
				} else {
					return;
				}
			} else if (ReadBack(a_dev, a_ctx, reinterpret_cast<ID3D11Buffer*>(ts->vertexBuffer), vb) && vb.size() >= static_cast<std::size_t>(nv) * stride &&
				ReadBack(a_dev, a_ctx, reinterpret_cast<ID3D11Buffer*>(ts->indexBuffer), ib) && ib.size() >= static_cast<std::size_t>(nt) * 6) {
				vdata = vb.data();
				idata = reinterpret_cast<const std::uint16_t*>(ib.data());
				fromCard = true;
			} else if (ts->rawVertexData && ts->rawIndexData) {
				vdata = ts->rawVertexData;
				idata = ts->rawIndexData;
			} else {
				return;
			}
			using A = RE::BSGraphics::Vertex;
			bool                full = desc.HasFlag(A::VF_FULLPREC);
			const bool          hasUv = desc.HasFlag(A::VF_UV);
			const bool          hasN = desc.HasFlag(A::VF_NORMAL);
			// the position is always first (the descriptor's first field after the size is the 'dynamic' size, not an offset)
			const std::uint32_t oP = 0, oUv = desc.GetAttributeOffset(A::VA_TEXCOORD0), oN = desc.GetAttributeOffset(A::VA_NORMAL);
			// the position's own size says how it's kept: where the next thing starts (16 bytes: four floats; 8: halves).
			// The flag isn't to be trusted: Special Edition keeps them full while the flag says half
			if (const std::uint32_t next = hasUv ? oUv : hasN ? oN : stride; next >= 16) {
				full = true;
			} else if (next == 8) {
				full = false;
			}
			if ((hasUv && oUv + 4 > stride) || (hasN && oN + 3 > stride) || (full ? 12u : 6u) > stride) {
				return;  // (a layout it can't be)
			}
			// each vertex's bones, as they rest in the model: the blend of (bone's place in the model x skin to bone)
			std::vector<std::vector<std::pair<int, float>>> vbones;
			std::vector<RE::NiTransform>                     boneXf;
			if (skin) {
				SkinPose(rd.skinInstance.get(), skin, nv, vbones, boneXf);
			}
			Raw r;
			r.p.reserve(nv);
			r.n.reserve(nv);
			r.uv.reserve(static_cast<std::size_t>(nv) * 2);
			for (int k = 0; k < nv; ++k) {
				const std::uint8_t* b = vdata + static_cast<std::size_t>(k) * stride;
				RE::NiPoint3        p;
				if (full) {
					float f[3];
					std::memcpy(f, b + oP, 12);
					p = { f[0], f[1], f[2] };
				} else {
					std::uint16_t h[3];
					std::memcpy(h, b + oP, 6);
					p = { Half(h[0]), Half(h[1]), Half(h[2]) };
				}
				RE::NiPoint3 n(0.0f, 0.0f, 1.0f);
				if (hasN) {
					n = { b[oN] / 127.5f - 1.0f, b[oN + 1] / 127.5f - 1.0f, b[oN + 2] / 127.5f - 1.0f };
				}
				if (!vbones.empty() && !vbones[k].empty()) {
					RE::NiPoint3 sp, sn;
					for (const auto& [bi, wt] : vbones[k]) {
						sp += (boneXf[bi] * p) * wt;
						sn += (boneXf[bi].rotate * n) * wt;
					}
					r.p.push_back(sp);  // (in the model already: its bones' places include everything above it)
					r.n.push_back(sn);
				} else {
					r.p.push_back(w * p);
					r.n.push_back(w.rotate * n);
				}
				if (hasUv) {
					std::uint16_t h[2];
					std::memcpy(h, b + oUv, 4);
					r.uv.push_back(Half(h[0]));
					r.uv.push_back(Half(h[1]));
				} else {
					r.uv.push_back(0.0f);
					r.uv.push_back(0.0f);
				}
			}
			// the triangles: any that point past its vertices left out (not joined to the first one)
			r.i.reserve(static_cast<std::size_t>(nt) * 3);
			int bad = 0;
			for (int t = 0; t < nt; ++t) {
				const std::uint16_t a = idata[t * 3], b = idata[t * 3 + 1], c = idata[t * 3 + 2];
				if (a >= nv || b >= nv || c >= nv) {
					++bad;
					continue;
				}
				r.i.push_back(a);
				r.i.push_back(b);
				r.i.push_back(c);
			}
			spdlog::info("Icons: shape '{}': {} vertices, {} triangles ({} left out), {} bytes each, {} precision, {}", a_o->name.c_str(), nv, nt, bad,
				stride, full ? "full" : "half", fromCard ? fmt::format("from the card ({} / {} bytes)", vb.size(), ib.size()) : std::string("the game's copy"));
			// its colours: the diffuse texture, once the game has it loaded
			if (auto* mat = static_cast<RE::BSLightingShaderMaterialBase*>(light->material)) {
				if (auto* t = mat->diffuseTexture.get()) {
					if (t->rendererTexture && t->rendererTexture->resourceView) {
						r.tex = reinterpret_cast<ID3D11ShaderResourceView*>(t->rendererTexture->resourceView);
					} else {
						r.texPending = true;
					}
				}
			}
			r.cutout = rd.alphaProperty.get() != nullptr;
			a_out.push_back(std::move(r));
		}

		// the picture: the model from a little above, front left (its front is the side that faces you when you place it)
		ID3D11ShaderResourceView* Draw(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, std::vector<Raw>& a_raw, bool a_faced)
		{
			RE::NiPoint3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
			for (const auto& r : a_raw) {
				for (const auto& p : r.p) {
					lo = { (std::min)(lo.x, p.x), (std::min)(lo.y, p.y), (std::min)(lo.z, p.z) };
					hi = { (std::max)(hi.x, p.x), (std::max)(hi.y, p.y), (std::max)(hi.z, p.z) };
				}
			}
			if (hi.x < lo.x) {
				return nullptr;
			}
			const RE::NiPoint3 c = (lo + hi) * 0.5f;
			RE::NiPoint3       back(-0.42f, 1.0f, 0.5f);  // camera side: +Y (the front), a little left, above
			// A wall piece (a mounted head, a basket, a banner) starts at its origin, on the wall, and stands out one way:
			// that way's its front (it had been drawn from behind, or the side). A piece of the catalog comes already
			// turned to face +Y (Placement::PicturePose)
			if (!a_faced) {
				const float rx = std::fabs(c.x) / (std::max)(hi.x - lo.x, 0.01f), ry = std::fabs(c.y) / (std::max)(hi.y - lo.y, 0.01f);
				if (ry > 0.25f && ry >= rx) {
					back = RE::NiPoint3(c.y > 0.0f ? -0.42f : 0.42f, c.y > 0.0f ? 1.0f : -1.0f, 0.5f);  // (out along +Y or -Y)
				} else if (rx > 0.25f) {
					back = RE::NiPoint3(c.x > 0.0f ? 1.0f : -1.0f, c.x > 0.0f ? 0.42f : -0.42f, 0.5f);  // (out along +X or -X)
				}
			}
			back.Unitize();
			const RE::NiPoint3 f = back * -1.0f;  // looking along
			RE::NiPoint3       rt = f.UnitCross(RE::NiPoint3(0.0f, 0.0f, 1.0f));
			const RE::NiPoint3 up = rt.UnitCross(f);
			// fit: the corners of its box, seen this way
			float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
			for (int k = 0; k < 8; ++k) {
				const RE::NiPoint3 q((k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z);
				const RE::NiPoint3 d = q - c;
				const float        x = d.Dot(rt), y = d.Dot(up), z = d.Dot(f);
				x0 = (std::min)(x0, x), x1 = (std::max)(x1, x);
				y0 = (std::min)(y0, y), y1 = (std::max)(y1, y);
				z0 = (std::min)(z0, z), z1 = (std::max)(z1, z);
			}
			const float half = (std::max)(x1 - x0, y1 - y0) * 0.5f * 1.1f + 0.01f;
			const float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
			const float zr = (std::max)(z1 - z0, 1.0f) * 1.2f, zb = z0 - (z1 - z0) * 0.1f;
			std::vector<Mesh> meshes;
			for (auto& r : a_raw) {
				Mesh m;
				m.tex = r.tex;
				m.cutout = r.cutout && r.tex;
				m.v.resize(r.p.size());
				for (std::size_t k = 0; k < r.p.size(); ++k) {
					const RE::NiPoint3 d = r.p[k] - c;
					RE::NiPoint3       n = r.n[k];
					auto&              v = m.v[k];
					v.x = (d.Dot(rt) - cx) / half;
					v.y = (d.Dot(up) - cy) / half;
					v.z = std::clamp((d.Dot(f) - zb) / zr, 0.0f, 1.0f);
					v.nx = n.Dot(rt), v.ny = n.Dot(up), v.nz = n.Dot(f);
					v.u = r.uv[k * 2], v.v = r.uv[k * 2 + 1];
				}
				m.i = std::move(r.i);
				meshes.push_back(std::move(m));
			}
			// the target
			D3D11_TEXTURE2D_DESC td{};
			td.Width = td.Height = kSize;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			ID3D11Texture2D* tex = nullptr;
			if (FAILED(a_dev->CreateTexture2D(&td, nullptr, &tex)) || !tex) {
				return nullptr;
			}
			D3D11_TEXTURE2D_DESC dd = td;
			dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
			dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
			ID3D11Texture2D*          depth = nullptr;
			ID3D11RenderTargetView*   rtv = nullptr;
			ID3D11DepthStencilView*   dsv = nullptr;
			ID3D11ShaderResourceView* srv = nullptr;
			a_dev->CreateTexture2D(&dd, nullptr, &depth);
			a_dev->CreateRenderTargetView(tex, nullptr, &rtv);
			if (depth) {
				a_dev->CreateDepthStencilView(depth, nullptr, &dsv);
			}
			a_dev->CreateShaderResourceView(tex, nullptr, &srv);
			if (rtv && dsv && srv) {
				const float clear[4] = { 0, 0, 0, 0 };
				a_ctx->ClearRenderTargetView(rtv, clear);
				a_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
				a_ctx->OMSetRenderTargets(1, &rtv, dsv);
				D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f };
				a_ctx->RSSetViewports(1, &vp);
				a_ctx->RSSetState(g_rs);
				a_ctx->OMSetDepthStencilState(g_dss, 0);
				const float bf[4] = { 0, 0, 0, 0 };
				a_ctx->OMSetBlendState(g_bs, bf, 0xFFFFFFFF);
				a_ctx->IASetInputLayout(g_il);
				a_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
				a_ctx->VSSetShader(g_vs, nullptr, 0);
				a_ctx->PSSetShader(g_ps, nullptr, 0);
				a_ctx->GSSetShader(nullptr, nullptr, 0);
				a_ctx->HSSetShader(nullptr, nullptr, 0);
				a_ctx->DSSetShader(nullptr, nullptr, 0);
				a_ctx->PSSetSamplers(0, 1, &g_smp);
				a_ctx->PSSetConstantBuffers(0, 1, &g_cb);
				for (const auto& m : meshes) {
					if (m.v.empty() || m.i.empty()) {
						continue;
					}
					D3D11_BUFFER_DESC b{};
					b.Usage = D3D11_USAGE_IMMUTABLE;
					b.BindFlags = D3D11_BIND_VERTEX_BUFFER;
					b.ByteWidth = static_cast<UINT>(m.v.size() * sizeof(V));
					D3D11_SUBRESOURCE_DATA sv{ m.v.data(), 0, 0 };
					ID3D11Buffer *vbuf = nullptr, *ibuf = nullptr;
					a_dev->CreateBuffer(&b, &sv, &vbuf);
					b.BindFlags = D3D11_BIND_INDEX_BUFFER;
					b.ByteWidth = static_cast<UINT>(((m.i.size() * 2) + 3) & ~3u);
					std::vector<std::uint16_t> ipad(m.i);
					ipad.resize(b.ByteWidth / 2, 0);
					D3D11_SUBRESOURCE_DATA si{ ipad.data(), 0, 0 };
					a_dev->CreateBuffer(&b, &si, &ibuf);
					if (vbuf && ibuf) {
						const float opt[4] = { m.tex ? 1.0f : 0.0f, m.cutout ? 1.0f : 0.0f, 0, 0 };
						a_ctx->UpdateSubresource(g_cb, 0, nullptr, opt, 0, 0);
						ID3D11ShaderResourceView* t = m.tex;
						a_ctx->PSSetShaderResources(0, 1, &t);
						const UINT stride = sizeof(V), off = 0;
						a_ctx->IASetVertexBuffers(0, 1, &vbuf, &stride, &off);
						a_ctx->IASetIndexBuffer(ibuf, DXGI_FORMAT_R16_UINT, 0);
						a_ctx->DrawIndexed(static_cast<UINT>(m.i.size()), 0, 0);
					}
					if (vbuf) {
						vbuf->Release();
					}
					if (ibuf) {
						ibuf->Release();
					}
				}
				ID3D11ShaderResourceView* none = nullptr;
				a_ctx->PSSetShaderResources(0, 1, &none);
				a_ctx->OMSetRenderTargets(0, nullptr, nullptr);
			} else if (srv) {
				srv->Release();
				srv = nullptr;
			}
			if (rtv) {
				rtv->Release();
			}
			if (dsv) {
				dsv->Release();
			}
			if (depth) {
				depth->Release();
			}
			tex->Release();  // (the view keeps it)
			return srv;
		}

		// one picture: false while its textures are still on their way (and it's young enough to wait for them)
		bool DrawOne(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, Entry& a_e, ID3D11ShaderResourceView*& a_out)
		{
			std::vector<Raw> raw;
			g_dropRoot = a_e.faced ? a_e.node.get() : nullptr;
			Collect(a_dev, a_ctx, a_e.node.get(), RE::NiTransform(), raw, 0);
			g_dropRoot = nullptr;
			if (a_e.posed) {
				const auto& m = a_e.pose.entry;
				auto        turn = [&](RE::NiPoint3& a_v) {
                    a_v = RE::NiPoint3(m[0][0] * a_v.x + m[0][1] * a_v.y + m[0][2] * a_v.z, m[1][0] * a_v.x + m[1][1] * a_v.y + m[1][2] * a_v.z,
                        m[2][0] * a_v.x + m[2][1] * a_v.y + m[2][2] * a_v.z);
				};
				for (auto& r : raw) {
					std::for_each(r.p.begin(), r.p.end(), turn);
					std::for_each(r.n.begin(), r.n.end(), turn);
				}
			}
			const bool young = std::chrono::steady_clock::now() - a_e.loadedAt < std::chrono::seconds(4);
			if (young && std::any_of(raw.begin(), raw.end(), [](const Raw& r) { return r.texPending; })) {
				return false;
			}
			a_out = raw.empty() ? nullptr : Draw(a_dev, a_ctx, raw, a_e.faced);
			return true;
		}

		int SafeDrawOne(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, Entry& a_e, ID3D11ShaderResourceView*& a_out)
		{
			__try {
				return DrawOne(a_dev, a_ctx, a_e, a_out) ? 1 : 0;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return -1;
			}
		}
	}

	void Want(RE::FormID a_i)
	{
		std::lock_guard lk(g_mtx);
		if (auto [it, fresh] = g_e.try_emplace(a_i); fresh) {
			it->second.order = ++g_seq;
		}
	}

	void WantFile(RE::FormID a_i)
	{
		std::lock_guard lk(g_mtx);
		auto [it, fresh] = g_e.try_emplace(a_i);
		auto& e = it->second;
		if (fresh) {
			e.order = ++g_seq;
		}
		if (!e.file) {
			e.file = true;
			if (e.st == St::Done) {
				e.st = St::Wanted;  // (drawn already, for the ImGui bar: again, to be kept)
				if (e.srv) {
					e.srv->Release();
					e.srv = nullptr;
				}
			}
		}
	}

	void SetSaver(void (*a_saver)(RE::FormID, std::vector<std::uint8_t>&&, unsigned, unsigned)) { g_saver = a_saver; }

	void* Get(RE::FormID a_i)
	{
		std::lock_guard lk(g_mtx);
		auto it = g_e.find(a_i);
		return it != g_e.end() && it->second.st == St::Done ? static_cast<void*>(it->second.srv) : nullptr;
	}

	bool PrepareOne()
	{
		RE::FormID         want = 0;
		bool               any = false;
		std::int64_t       best = 0;
		std::vector<RE::NiPointer<RE::NiNode>> drop;
		{
			std::lock_guard lk(g_mtx);
			for (auto& [i, e] : g_e) {
				if (e.release && e.node) {
					drop.push_back(std::move(e.node));  // (let go of here, on the game's thread)
					e.node = nullptr;
					e.release = false;
				}
				if (e.st == St::Wanted && (!any || e.order < best)) {
					want = i;
					best = e.order;
					any = true;
				}
			}
		}
		drop.clear();
		if (!any) {
			return false;
		}
		auto*       base = RE::TESForm::LookupByID<RE::TESBoundObject>(want);
		const char* path = nullptr;
		if (auto* armor = base ? base->As<RE::TESObjectARMO>() : nullptr) {
			path = armor->worldModels[RE::SEXES::kMale].GetModel();  // (armour: as it lies on the ground)
			if (!path || !*path) {
				path = armor->worldModels[RE::SEXES::kFemale].GetModel();
			}
		} else if (auto* model = base ? base->As<RE::TESModel>() : nullptr) {
			path = model->GetModel();
		}
		RE::NiPointer<RE::NiNode> node;
		if (path && *path) {
			RE::BSModelDB::DBTraits::ArgsType args;
			const auto err = RE::BSModelDB::Demand(path, node, args);
			if (err != RE::BSResource::ErrorCode::kNone) {
				node = nullptr;
			}
		}
		float tilt = 0.0f, roll = 0.0f, turn = 0.0f;
		const bool faced = Placement::PicturePose(base, tilt, roll, turn);
		std::lock_guard lk(g_mtx);
		auto& e = g_e[want];
		e.faced = faced;
		e.posed = std::fabs(tilt) > 0.01f || std::fabs(roll) > 0.01f || std::fabs(std::remainder(turn, 6.2831853f)) > 0.01f;
		if (e.posed) {
			// stood up as it comes to hand, then turned about the vertical so its front faces the camera's side (+Y)
			RE::NiMatrix3 stand;
			stand.EulerAnglesToAxesZXY(tilt, roll, 0.0f);
			const float   c = std::cos(turn), s = std::sin(turn);
			const float   rz[3][3] = { { c, -s, 0.0f }, { s, c, 0.0f }, { 0.0f, 0.0f, 1.0f } };
			for (int r = 0; r < 3; ++r) {
				for (int k = 0; k < 3; ++k) {
					e.pose.entry[r][k] = rz[r][0] * stand.entry[0][k] + rz[r][1] * stand.entry[1][k] + rz[r][2] * stand.entry[2][k];
				}
			}
		}
		if (node) {
			e.node = node;
			e.loadedAt = std::chrono::steady_clock::now();
			e.st = St::Loaded;
		} else {
			e.st = St::Failed;  // (a mannequin: an actor, no model of its own)
			if (base && !base->Is(RE::FormType::NPC)) {
				spdlog::warn("Icons: {} ({:08X}): its model ({}) couldn't be loaded: no picture", base->GetName(), want, path ? path : "none");
			}
		}
		return true;
	}

	void Hurry(const std::vector<RE::FormID>& a_ids)
	{
		std::lock_guard lk(g_mtx);
		g_front -= static_cast<std::int64_t>(a_ids.size()) + 1;
		std::int64_t o = g_front;
		for (const auto id : a_ids) {
			if (auto it = g_e.find(id); it != g_e.end()) {
				it->second.order = ++o;  // (in the order they're shown)
			}
		}
	}

	void Prepare()
	{
		// a few models a frame, the ones on screen first, while they take little time
		const auto t0 = std::chrono::steady_clock::now();
		for (int k = 0; k < 4 && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(6); ++k) {
			if (!PrepareOne()) {
				return;
			}
		}
	}

	void Render(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx)
	{
		if (!a_dev || !a_ctx) {
			return;
		}
		int drawn = 0;
		std::lock_guard lk(g_mtx);
		for (auto& [i, e] : g_e) {
			if (e.st != St::Loaded || !e.node) {
				continue;
			}
			if (!MakeKit(a_dev)) {
				return;
			}
			ID3D11ShaderResourceView* srv = nullptr;
			const int                 r = SafeDrawOne(a_dev, a_ctx, e, srv);
			if (r == 0) {
				continue;  // (its textures aren't in yet)
			}
			e.st = r > 0 && srv ? St::Done : St::Failed;
			e.srv = srv;
			e.release = true;
			if (e.file && srv && g_saver) {
				std::vector<std::uint8_t> px;
				unsigned                  w = 0, h = 0;
				if (ReadPixels(a_dev, a_ctx, srv, px, w, h)) {
					g_saver(i, std::move(px), w, h);
				}
			}
			if (r < 0) {
				auto* f = RE::TESForm::LookupByID(i);
				spdlog::warn("Icons: {} ({:08X}): its picture couldn't be drawn", f && f->GetName() ? f->GetName() : "?", i);
			}
			if (++drawn >= 4) {
				break;
			}
		}
	}

	void RenderAlone(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx)
	{
		if (!a_dev || !a_ctx) {
			return;
		}
		{
			std::lock_guard lk(g_mtx);
			if (std::none_of(g_e.begin(), g_e.end(), [](const auto& a_p) { return a_p.second.st == St::Loaded && a_p.second.node; })) {
				return;  // (nothing to draw: the device left alone)
			}
		}
		// what the drawing changes, kept and put back
		ID3D11RenderTargetView*   rtv = nullptr;
		ID3D11DepthStencilView*   dsv = nullptr;
		UINT                      nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		D3D11_VIEWPORT            vps[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
		ID3D11RasterizerState*    rs = nullptr;
		ID3D11BlendState*         bs = nullptr;
		float                     bf[4]{};
		UINT                      mask = 0;
		ID3D11DepthStencilState*  dss = nullptr;
		UINT                      sref = 0;
		ID3D11InputLayout*        il = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY  topo{};
		ID3D11Buffer*             vb = nullptr;
		UINT                      vbStride = 0, vbOff = 0;
		ID3D11Buffer*             ib = nullptr;
		DXGI_FORMAT               ibFmt{};
		UINT                      ibOff = 0;
		ID3D11VertexShader*       vs = nullptr;
		ID3D11PixelShader*        ps = nullptr;
		ID3D11GeometryShader*     gs = nullptr;
		ID3D11HullShader*         hs = nullptr;
		ID3D11DomainShader*       ds = nullptr;
		ID3D11SamplerState*       smp = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		ID3D11Buffer*             cb = nullptr;
		a_ctx->OMGetRenderTargets(1, &rtv, &dsv);
		a_ctx->RSGetViewports(&nvp, vps);
		a_ctx->RSGetState(&rs);
		a_ctx->OMGetBlendState(&bs, bf, &mask);
		a_ctx->OMGetDepthStencilState(&dss, &sref);
		a_ctx->IAGetInputLayout(&il);
		a_ctx->IAGetPrimitiveTopology(&topo);
		a_ctx->IAGetVertexBuffers(0, 1, &vb, &vbStride, &vbOff);
		a_ctx->IAGetIndexBuffer(&ib, &ibFmt, &ibOff);
		a_ctx->VSGetShader(&vs, nullptr, nullptr);
		a_ctx->PSGetShader(&ps, nullptr, nullptr);
		a_ctx->GSGetShader(&gs, nullptr, nullptr);
		a_ctx->HSGetShader(&hs, nullptr, nullptr);
		a_ctx->DSGetShader(&ds, nullptr, nullptr);
		a_ctx->PSGetSamplers(0, 1, &smp);
		a_ctx->PSGetShaderResources(0, 1, &srv);
		a_ctx->PSGetConstantBuffers(0, 1, &cb);

		Render(a_dev, a_ctx);

		a_ctx->OMSetRenderTargets(1, &rtv, dsv);
		a_ctx->RSSetViewports(nvp, vps);
		a_ctx->RSSetState(rs);
		a_ctx->OMSetBlendState(bs, bf, mask);
		a_ctx->OMSetDepthStencilState(dss, sref);
		a_ctx->IASetInputLayout(il);
		a_ctx->IASetPrimitiveTopology(topo);
		a_ctx->IASetVertexBuffers(0, 1, &vb, &vbStride, &vbOff);
		a_ctx->IASetIndexBuffer(ib, ibFmt, ibOff);
		a_ctx->VSSetShader(vs, nullptr, 0);
		a_ctx->PSSetShader(ps, nullptr, 0);
		a_ctx->GSSetShader(gs, nullptr, 0);
		a_ctx->HSSetShader(hs, nullptr, 0);
		a_ctx->DSSetShader(ds, nullptr, 0);
		a_ctx->PSSetSamplers(0, 1, &smp);
		a_ctx->PSSetShaderResources(0, 1, &srv);
		a_ctx->PSSetConstantBuffers(0, 1, &cb);
		for (IUnknown* u : std::initializer_list<IUnknown*>{ rtv, dsv, rs, bs, dss, il, vb, ib, vs, ps, gs, hs, ds, smp, srv, cb }) {
			if (u) {
				u->Release();
			}
		}
	}
}
