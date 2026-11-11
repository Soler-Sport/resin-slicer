#include "rs/job.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>

#include "rs/ctb.h"
#include "rs/goo_writer.h"
#include "rs/preview.h"
#include "rs/raster.h"
#include "rs/slicer.h"
#include "rs/vuf.h"

namespace rs {

void arrangeOnPlatform(std::vector<Mesh>& meshes, const PrinterProfile& printer, double gap,
                       std::vector<std::string>* warnings) {
  if (meshes.empty()) return;
  double ax0, ay0, ax1, ay1;  // everything goes into the usable part of the plate, around its middle
  printer.usableArea(ax0, ay0, ax1, ay1);
  const double cx = (ax0 + ax1) / 2, cy = (ay0 + ay1) / 2;
  std::vector<Box> boxes;
  for (Mesh& m : meshes) {
    Box b = m.bounds();
    m.translate({-b.center().x, -b.center().y, -b.mn.z});
    boxes.push_back(m.bounds());
  }
  if (meshes.size() == 1) {
    meshes[0].translate({cx, cy, 0});
    return;
  }

  // Shelf packing, left to right, rows from the platform's low-Y edge.
  const double W = ax1 - ax0, H = ay1 - ay0;
  double x = 0, y = 0, rowH = 0, totalW = 0, totalH = 0;
  std::vector<Vec3> pos(meshes.size());
  for (size_t i = 0; i < meshes.size(); ++i) {
    const Vec3 s = boxes[i].size();
    if (x > 0 && x + s.x > W) {
      y += rowH + gap;
      x = 0;
      rowH = 0;
    }
    pos[i] = {x + s.x / 2, y + s.y / 2, 0};
    x += s.x + gap;
    rowH = std::max(rowH, s.y);
    totalW = std::max(totalW, x - gap);
    totalH = std::max(totalH, y + rowH);
  }
  if ((totalW > W || totalH > H) && warnings) warnings->push_back("models do not fit on the platform");
  for (size_t i = 0; i < meshes.size(); ++i)
    meshes[i].translate({pos[i].x - totalW / 2 + cx, pos[i].y - totalH / 2 + cy, 0});
}

bool sliceToFile(const SliceJobInput& in, const std::string& outPath, JobControl* ctl, SliceReport* report,
                 std::string& err) {
  if (in.mesh.empty()) {
    err = "nothing to slice";
    return false;
  }
  const PrinterProfile& pr = in.printer;
  const bool ctb = pr.format == FileFormat::Ctb5;
  if (pr.partitions < 1 || pr.xres % pr.partitions != 0) {
    err = "printer width is not divisible by the number of image sections";
    return false;
  }
  if (in.print.layerHeight <= 0) {
    err = "layer height must be positive";
    return false;
  }
  if (!ctb && (pr.pixelBitWidth < 1 || pr.pixelBitWidth > 3)) {
    err = "Goo v5.1 supports 1..3 bit gray";
    return false;
  }
  if (ctb && (pr.pixelBitWidth != 7 || pr.partitions != 1)) {
    err = "CTB v5 uses 7 bit gray and a single image section";
    return false;
  }

  SliceReport rep;
  const Box box = in.mesh.bounds();
  if (box.mn.z < -1e-6) rep.warnings.push_back("model extends below the platform; that part is not printed");
  if (box.mx.z > pr.sizeZ) rep.warnings.push_back("model is taller than the printer's build height");
  if (!pr.fitsArea(box.mn.x, box.mn.y, box.mx.x, box.mx.y))
    rep.warnings.push_back("model extends beyond the build area and will be clipped");

  const double h = in.print.layerHeight;
  if (box.mx.z / h > 200000) {  // a unit mistake in a model would otherwise ask for millions of layers
    err = "the model is too tall for this layer height: more than 200000 layers";
    return false;
  }
  const int layerCount = MeshSlicer::layerCountFor(box.mx.z, h);
  const MeshSlicer slicer(in.mesh, h, layerCount);
  const std::unique_ptr<MeshSlicer> cutSlicer = in.cuts.empty() ? nullptr : std::make_unique<MeshSlicer>(in.cuts, h, layerCount);

  RasterSpec spec;
  spec.width = pr.xres;
  spec.height = pr.yres;
  spec.partitions = pr.partitions;
  spec.maxLevel = (1 << pr.pixelBitWidth) - 1;
  spec.aa = in.print.antiAlias;
  spec.grayLevels = in.print.grayLevels;
  spec.pxPerMmX = pr.xres / pr.sizeX;
  spec.pxPerMmY = pr.yres / pr.sizeY;
  spec.flipX = pr.flipImageX;
  spec.flipY = pr.flipImageY;
  spec.shiftX = pr.originShiftX;
  spec.shiftY = pr.originShiftY;
  const uint64_t partPixels = static_cast<uint64_t>(pr.xres / pr.partitions) * static_cast<uint64_t>(pr.yres);
  const double pxAreaMm2 = (pr.sizeX / pr.xres) * (pr.sizeY / pr.yres);

  GooWriteInput gw;
  CtbWriteInput cw;
  if (ctb) {
    cw.layers.resize(static_cast<size_t>(layerCount));
  } else {
    gw.layers.resize(static_cast<size_t>(layerCount));
  }

  std::atomic<int> nextLayer{0}, done{0};
  std::atomic<uint64_t> areaSum{0};
  std::atomic<int> openChains{0};
  std::atomic<bool> failed{false};
  std::mutex mu;
  std::string workerErr;

  int threads = ctl && ctl->threads > 0 ? ctl->threads : static_cast<int>(std::thread::hardware_concurrency());
  threads = std::max(1, std::min(threads, layerCount));

  auto worker = [&] {
    try {
    std::vector<Contour> contours, cuts;
    for (;;) {
      if (failed || (ctl && ctl->cancel)) return;
      const int i = nextLayer++;
      if (i >= layerCount) return;
      SliceStats st;
      slicer.slice(i, contours, &st);
      offsetContours(contours, layerOffset(in.print, i));
      openChains += st.openChains;
      if (cutSlicer) cutSlicer->slice(i, cuts);

      std::vector<std::unique_ptr<RunEncoder>> encs;
      std::vector<RunEncoder*> ptrs;
      if (ctb) {
        encs.push_back(std::make_unique<CtbRleEncoder>());
      } else {
        for (int p = 0; p < pr.partitions; ++p) encs.push_back(std::make_unique<VufEncoder>(pr.pixelBitWidth));
      }
      for (auto& e : encs) ptrs.push_back(e.get());
      const RasterStats rs = rasterizeToEncoders(contours, spec, ptrs, cutSlicer ? &cuts : nullptr);
      areaSum += rs.levelSum;

      for (auto& e : encs) {
        if (e->pixels() != partPixels) {
          std::lock_guard<std::mutex> lk(mu);
          workerErr = "internal error: layer " + std::to_string(i) + " produced a wrong pixel count";
          failed = true;
          return;
        }
      }
      if (ctb) {
        CtbLayer& L = cw.layers[static_cast<size_t>(i)];
        L.params = layerParams(in.print, i);
        L.z = static_cast<double>(static_cast<float>(i + 1) * static_cast<float>(h));  // float32 product, as the vendor
        L.rle = encs[0]->finish();
        L.areaMm2 = static_cast<float>(static_cast<double>(rs.nonzero) * pxAreaMm2);
      } else {
        GooLayer& gl = gw.layers[static_cast<size_t>(i)];
        gl.params = layerParams(in.print, i);
        gl.z = (i + 1) * h;
        for (auto& e : encs) gl.parts.push_back(e->finish());
      }
      const int d = ++done;
      if (ctl && ctl->progress) {
        std::lock_guard<std::mutex> lk(mu);
        ctl->progress(d, layerCount);
      }
    }
    } catch (const std::exception& e) {  // out of memory on a huge layer: an error, not the end of the program
      std::lock_guard<std::mutex> lk(mu);
      workerErr = std::string("slicing failed: ") + e.what();
      failed = true;
    }
  };
  std::vector<std::thread> pool;
  for (int t = 0; t < threads; ++t) pool.emplace_back(worker);
  for (auto& t : pool) t.join();

  if (failed) {
    err = workerErr;
    return false;
  }
  if (ctl && ctl->cancel) {
    err = "cancelled";
    return false;
  }

  rep.layerCount = layerCount;
  rep.openChains = openChains;
  if (openChains > 0)
    rep.warnings.push_back("mesh is not watertight: " + std::to_string(openChains.load()) +
                           " open contour fragment(s) were ignored");
  rep.volumeMm3 = static_cast<double>(areaSum.load()) / spec.maxLevel * pxAreaMm2 * h;
  rep.grams = rep.volumeMm3 / 1000.0 * in.resin.density;
  rep.cost = rep.volumeMm3 / 1e6 * in.resin.pricePerLiter;
  rep.printSeconds = estimateJobSeconds(in.print, pr, layerCount);

  JobStats stats;
  stats.printSeconds = static_cast<uint32_t>(rep.printSeconds + 0.5);
  stats.volumeMm3 = static_cast<float>(rep.volumeMm3);
  stats.grams = static_cast<float>(rep.grams);
  stats.cost = static_cast<float>(rep.cost);

  if (ctb) {
    cw.printer = pr;
    cw.print = in.print;
    cw.resin = in.resin;
    cw.stats = stats;
    renderPreviewRGB(in.mesh, pr.ctb.previewWidth, pr.ctb.previewHeight, cw.previewRgb);
    if (!writeCtb5(outPath, cw, err)) return false;
  } else {
    gw.printer = pr;
    gw.print = in.print;
    gw.resin = in.resin;
    gw.softwareName = in.softwareName;
    gw.softwareVersion = in.softwareVersion;
    gw.stats = stats;
    gw.smallPreview565 = renderPreview565(in.mesh, kSmallPreview);
    gw.bigPreview565 = renderPreview565(in.mesh, kBigPreview);
    if (!writeGooV51(outPath, gw, err)) return false;
  }
  if (report) *report = rep;
  return true;
}

}  // namespace rs
