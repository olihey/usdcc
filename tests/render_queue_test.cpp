// The render queue server (docs/in-progress/RENDER_NODE.md §4.4, §4.5) in one process: a queue
// hosting a render queue room, a render node and artists in it, with a test renderer. Submitting
// and refusing, the frames under the output root, a restart that keeps what was done, frames
// fetched by the artist, the jobs in the Render Queue panel with who may cancel them, the
// queue's row in the Swarm panel, the queue's web page and its token, and the wire formats.
#include "test_harness.h"
#include "test_settings.h"

#include "peers_test_support.h"
#include "usdcc/node/queue_web.h"

#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/peers/room.h"
#include "usdcc/ui/file_manager.h"
#include "usdcc/usd/linear_exr.h"
#include "usdcc/peers/state.h"
#include "usdcc/usd/render/render_job.h"
#include "usdcc/usd/render/render_network.h"
#include "usdcc/usd/render/render_queue.h"
#include "usdcc/usd/render/render_queue_panel.h"
#include "usdcc/usd/render/render_scheduler.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/render/swarm_panel.h"
#include "usdcc/usd/render_view_panel.h"

#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdRender/product.h>
#include <pxr/usd/usdRender/settings.h>
#include <pxr/usd/usdRender/var.h>

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QHostAddress>
#include <QJsonArray>
#include <QLabel>
#include <QMenu>
#include <QTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <map>
#include <memory>
#include <mutex>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::render;
using usdcc::peers::Peer;
using usdcc::peers::Room;
using usdcc::peers::RoomType;
using usdcc::peers::test::RawMember;
using usdcc::peers::test::waitUntil;

namespace {

// The toasts the log asks for while it lives, with their messages.
class Toasts {
public:
    Toasts() { usdcc::core::LogHub::instance().addSink(m_sink, false); }
    ~Toasts() { usdcc::core::LogHub::instance().removeSink(m_sink.get()); }
    // The first one with this title.
    std::optional<usdcc::core::LogRecord> titled(const std::string& title) const {
        const std::lock_guard lock(m_sink->mutex);
        for (const usdcc::core::LogRecord& record : m_sink->records) {
            if (record.toast->title == title) return record;
        }
        return std::nullopt;
    }

private:
    struct Sink : usdcc::core::LogSink {
        mutable std::mutex mutex;
        std::vector<usdcc::core::LogRecord> records;
        void onRecord(const usdcc::core::LogRecord& record) override {
            const std::lock_guard lock(mutex);
            if (record.toast) records.push_back(record);
        }
    };
    std::shared_ptr<Sink> m_sink = std::make_shared<Sink>();
};

// R = x / width, G = y / height, B = the frame. Hangs for the tasks `hang` says.
class QueueGradient : public FinalRenderer {
public:
    std::string id() const override { return "test.queue"; }
    std::string name() const override { return "Queue Gradient"; }
    Capabilities capabilities() const override { return {true, true}; }
    std::vector<std::string> namespaces() const override { return {"queue"}; }
    std::vector<RenderSettingField> settingsSchema() const override { return {}; }
    struct Handle : RenderTaskHandle {
        void cancel() override {}
    };
    std::unique_ptr<RenderTaskHandle> start(const RenderTask& task, TaskCallbacks callbacks) override {
        ++started[{task.frame, task.region.x * 10000 + task.region.y}];
        if (hang && hang(task)) return std::make_unique<Handle>();
        FloatImage image(task.region.width, task.region.height);
        for (int y = 0; y < image.height; ++y)
            for (int x = 0; x < image.width; ++x) {
                float* p = image.row(y) + x * 4;
                p[0] = float(task.region.x + x) / task.resolution[0];
                p[1] = float(task.region.y + y) / task.resolution[1];
                p[2] = float(task.frame);
                p[3] = 1.0f;
            }
        std::map<std::string, FloatImage> images;
        for (const RenderAov& aov : task.aovs) images[aov.name] = image;
        callbacks.finished(std::move(images));
        return std::make_unique<Handle>();
    }
    int startedFor(double frame) const {
        int count = 0;
        for (const auto& [key, n] : started) count += key.first == frame ? n : 0;
        return count;
    }
    int total() const {
        int count = 0;
        for (const auto& [key, n] : started) count += n;
        return count;
    }
    std::map<std::pair<double, int>, int> started;
    std::function<bool(const RenderTask&)> hang;
};

struct Registered {
    std::shared_ptr<QueueGradient> renderer = std::make_shared<QueueGradient>();
    Registered() { FinalRenderers::instance().add(renderer); }
    ~Registered() { FinalRenderers::instance().remove(renderer->id()); }
};

usdcc::peers::Profile profile(const QString& name) {
    usdcc::peers::Profile p;
    p.name = name;
    p.identity = usdcc::peers::Identity::generate();
    p.instance = name.toLower();
    return p;
}

std::unique_ptr<Room> join(Room& host, const usdcc::peers::Profile& who) {
    usdcc::peers::JoinOptions options;
    options.profile = who;
    options.type = RoomType::RenderQueue;
    options.secret = host.secret();
    std::unique_ptr<Room> room(Room::join(QStringLiteral("127.0.0.1:%1").arg(host.port()), options));
    waitUntil([&] { return room->state() == Room::State::Open; }, 10000);
    return room;
}

// The queue: its room, its queue, its network, the server.
struct Queue {
    usdcc::peers::Profile who = profile(QStringLiteral("Farm queue"));
    std::unique_ptr<Room> room;
    std::unique_ptr<RenderScheduler> scheduler;
    std::unique_ptr<RenderNetwork> network;
    std::unique_ptr<RenderQueueServer> server;
    QTemporaryDir networkFolder;
    std::string distribute = "peers";  // "both": as usdcc_node queue --render

    void start(const QString& state, const QString& root, const QStringList& accepted, const QStringList& admins = {}) {
        usdcc::peers::HostOptions host;
        host.name = QStringLiteral("Farm");
        host.type = RoomType::RenderQueue;
        host.profile = who;
        QString error;
        room.reset(Room::host(host, nullptr, &error));
        CHECK(room != nullptr, "the queue's room: %s", qPrintable(error));
        scheduler = std::make_unique<RenderScheduler>();
        RenderNetworkOptions options;
        options.folder = networkFolder.path();
        options.scheduler = scheduler.get();
        options.isNode = [] { return false; };
        network = std::make_unique<RenderNetwork>(std::move(options));
        RenderQueueOptions queue;
        queue.name = QStringLiteral("Farm queue");
        queue.stateFolder = state;
        queue.outputRoot = root;
        queue.scheduler = scheduler.get();
        queue.distribute = distribute;
        queue.accepts = [accepted](const Peer& p) { return accepted.contains(p.fingerprint); };
        queue.isAdmin = [admins](const Peer& p) { return admins.contains(p.fingerprint); };
        server = std::make_unique<RenderQueueServer>(std::move(queue));
        server->restore();
        if (!room) return;
        network->addRoom(room.get());
        server->addRoom(room.get());
    }
    void stop() {
        server.reset();
        network.reset();
        scheduler.reset();
        room.reset();
    }
};

// A render node that trusts the queue.
struct Node {
    usdcc::peers::Profile who = profile(QStringLiteral("Node"));
    std::unique_ptr<Room> room;
    RenderScheduler scheduler;
    QTemporaryDir folder;
    std::unique_ptr<RenderNetwork> network;

    Node(Room& host, const QString& queueFingerprint) {
        room = join(host, who);
        RenderNetworkOptions options;
        options.folder = folder.path();
        options.scheduler = &scheduler;
        options.isNode = [] { return true; };
        options.trusted = [queueFingerprint](const Peer& p) { return p.fingerprint == queueFingerprint; };
        network = std::make_unique<RenderNetwork>(std::move(options));
        network->addRoom(room.get());
    }
};

// An artist's instance: its room and its client.
struct Artist {
    usdcc::peers::Profile who;
    std::unique_ptr<Room> room;
    QTemporaryDir folder;
    std::unique_ptr<RenderQueueClient> client;
    QStringList queued, refused, denied;

    Artist(Room& host, const QString& name) : who(profile(name)) {
        room = join(host, who);
        RenderQueueClient::Options options;
        options.folder = folder.path();
        client = std::make_unique<RenderQueueClient>(options);
        client->addRoom(room.get());
        QObject::connect(client.get(), &RenderQueueClient::queued, client.get(),
                         [this](const QString&, const QString& id, int) { queued.append(id); });
        QObject::connect(client.get(), &RenderQueueClient::refused, client.get(),
                         [this](const QString&, const QString& reason) { refused.append(reason); });
        QObject::connect(client.get(), &RenderQueueClient::denied, client.get(),
                         [this](const QString&, const QString& reason) { denied.append(reason); });
    }
};

// A job of the test renderer: frames 1 and 2, 2 × 2 tiles, 32 × 16, to `output`.
RenderJobPtr shotJob(const QString& output) {
    UsdStageRefPtr stage = UsdStage::CreateInMemory("queue_shot.usda");
    stage->SetStartTimeCode(1);
    stage->SetEndTimeCode(2);
    UsdGeomSphere::Define(stage, SdfPath("/World/Ball"));
    UsdGeomCamera camera = UsdGeomCamera::Define(stage, SdfPath("/World/Cam"));
    UsdGeomXformCommonAPI(camera).SetTranslate(GfVec3d(0, 0, 10));
    const SdfPath settings = createRenderSettings(stage);
    const UsdPrim prim = stage->GetPrimAtPath(settings);
    UsdRenderSettings(prim).GetResolutionAttr().Set(GfVec2i(32, 16));
    setJobOption(prim, jobattr::renderer, VtValue(std::string("test.queue")));
    setJobOption(prim, jobattr::tiles, VtValue(GfVec2i(2, 2)));
    setJobOption(prim, jobattr::output, VtValue(output.toStdString()));
    JobRequest request;
    request.stage = stage;
    request.settings = settings;
    request.frames = JobRequest::Frames::Range;
    PeerDispatch dispatch;
    dispatch.distribute = "queue";
    request.dispatch = dispatch;
    std::string error;
    RenderJobPtr job = makeRenderJob(request, &error);
    CHECK(job != nullptr, "a job: %s", error.c_str());
    return job;
}

bool ended(const RenderJobPtr& job) {
    return job && (job->status == RenderJob::Status::Done || job->status == RenderJob::Status::Failed ||
                   job->status == RenderJob::Status::Cancelled);
}

}  // namespace

USDCC_TEST(render_queue_wire_formats) {
    Registered registered;
    RenderJobPtr job = shotJob(QStringLiteral("<stage>"));
    if (!job) return;
    job->tasks[1].status = JobTask::Status::Done;
    job->tasks[1].attempts = 2;
    job->files = {"a.exr"};
    job->spec.display.cullBackfaces = true;
    job->spec.display.cameraLight = true;
    for (JobTask& t : job->tasks) t.task.display = job->spec.display;
    const RenderJobPtr back = jobFromJson(jobToJson(*job, true), job->tasks.front().task.stage);
    CHECK(back && back->tasks.size() == 8 && back->frames == job->frames, "8 tasks of 2 frames back");
    if (!back) return;
    CHECK(back->tasks[1].status == JobTask::Status::Done && back->tasks[1].attempts == 2 && back->files == job->files,
          "with where they stand");
    CHECK(back->tasks[3].core == job->tasks[3].core && back->tasks[3].task.region == job->tasks[3].task.region &&
              back->tasks[3].frameIndex == job->tasks[3].frameIndex,
          "tiles where they were");
    CHECK(back->spec.resolution == GfVec2i(32, 16) && back->spec.options.tilesX == 2 && back->spec.camera == job->spec.camera &&
              back->spec.products.size() == 1 && back->spec.products.front().aovs.size() == job->spec.products.front().aovs.size(),
          "the spec");
    CHECK(back->spec.display == job->spec.display && back->tasks[3].task.display == job->spec.display, "the display, the spec's and its tasks'");

    CHECK(back->spec.pass.IsEmpty() && !jobToJson(*job, true)["spec"].toObject().contains("pass"), "no pass, and none said");
    {
        RenderJob characters = *job;
        characters.spec.pass = SdfPath("/Render/characters");
        for (JobTask& t : characters.tasks) t.task.renderPass = characters.spec.pass;
        const RenderJobPtr read = jobFromJson(jobToJson(characters, true), job->tasks.front().task.stage);
        CHECK(read && read->spec.pass == characters.spec.pass && read->tasks[3].task.renderPass == characters.spec.pass, "a pass travels");
        characters.spec.options.output.clear();
        const auto named = queueOutputPattern(characters, QDir::rootPath() + QStringLiteral("farm"), {}, nullptr);
        CHECK(named && named->find("<pass>") != std::string::npos, "and names the files: %s", named ? named->c_str() : "");
    }

    std::string error;
    // Absolute on every platform (C:/ isn't on Linux).
    const QString root = QDir::rootPath() + QStringLiteral("farm/renders");
    const QString keep = QDir::rootPath() + QStringLiteral("state/frames/q1");
    const std::string mine = (QDir::rootPath() + QStringLiteral("mine/<stage>")).toStdString();
    const std::string rootText = root.toStdString();
    CHECK(!job->folderName.empty() && back->folderName == job->folderName, "the job's own folder travels: %s",
          back->folderName.c_str());
    auto pattern = queueOutputPattern(*job, root, keep, &error);
    CHECK(pattern && *pattern == rootText + "/<job>/<stage>", "relative: in the job's folder under the root (%s)",
          pattern ? pattern->c_str() : error.c_str());
    job->spec.options.output = "renders/<job>_<stage>";
    pattern = queueOutputPattern(*job, root, keep, &error);
    CHECK(pattern && *pattern == rootText + "/renders/<job>_<stage>", "<job> says where it goes (%s)",
          pattern ? pattern->c_str() : error.c_str());
    job->spec.options.output = "<stage>";
    job->spec.options.output = rootText + "/shots/<stage>";
    pattern = queueOutputPattern(*job, root, {}, &error);
    CHECK(pattern && *pattern == rootText + "/shots/<stage>", "absolute inside the root");
    job->spec.options.output = mine;
    CHECK(!queueOutputPattern(*job, root, {}, &error) && error.find("root") != std::string::npos, "absolute outside: refused");
    job->spec.options.output = "../escape/<stage>";
    CHECK(!queueOutputPattern(*job, root, {}, &error), "out of the root with ..: refused");
    job->spec.options.output = mine;
    pattern = queueOutputPattern(*job, {}, keep, &error);
    CHECK(pattern && *pattern == keep.toStdString() + "/<stage>", "no root: the file name, kept for the artist");
    job->spec.options.output.clear();
    pattern = queueOutputPattern(*job, root, {}, &error);
    CHECK(pattern && *pattern == rootText + "/<job>/<stage>_<settings>", "none authored: the default name");
    // A folder name that would leave the output folder isn't taken.
    QJsonObject sneaky = jobToJson(*job, true);
    sneaky["jobFolder"] = QStringLiteral("../../escape");
    const RenderJobPtr dropped = jobFromJson(sneaky, nullptr);
    CHECK(dropped && dropped->folderName.empty(), "a folder name with a path in it is dropped");
}

// Phase 6 in one process: the artist submits and leaves; the node renders; the frames are
// under the root. An artist the queue doesn't accept is refused.
USDCC_TEST(render_queue_submit) {
    Registered registered;
    QTemporaryDir state, root;
    usdcc::peers::Profile artistWho = profile(QStringLiteral("Anna"));
    Queue queue;
    queue.start(state.path(), root.path(), {artistWho.identity.fingerprint()});
    if (!queue.room) return;
    Node node(*queue.room, queue.who.identity.fingerprint());
    auto artist = std::make_unique<Artist>(*queue.room, QStringLiteral("Anna"));
    artist->who = artistWho;  // the accepted one: rejoin with it
    artist->room = join(*queue.room, artistWho);
    artist->client = std::make_unique<RenderQueueClient>(RenderQueueClient::Options{artist->folder.path()});
    artist->client->addRoom(artist->room.get());
    QStringList queued;
    QObject::connect(artist->client.get(), &RenderQueueClient::queued, artist->client.get(),
                     [&queued](const QString&, const QString& id, int) { queued.append(id); });
    CHECK(waitUntil([&] { return artist->client->queues().size() == 1; }, 10000), "the artist sees the queue");
    CHECK(waitUntil([&] { return queue.scheduler->workers().size() == 1; }, 10000), "the node is the queue's worker");
    if (artist->client->queues().empty()) return;
    CHECK(artist->client->queues().front().name == QStringLiteral("Farm queue") && artist->client->queues().front().outputRoot,
          "by its name, writing to a shared path");
    CHECK(artist->client->queues().front().renders == std::optional<bool>(false), "and not rendering itself");

    RenderJobPtr job = shotJob(QStringLiteral("shots/<stage>"));
    if (!job) return;
    QString error;
    {
        // A queue from before passes doesn't say it takes them
        // (docs/in-progress/RENDER_PASSES.md §4.5).
        CHECK(artist->client->queues().front().passes, "this one takes render passes");
        usdcc::peers::PeerState* said = queue.room->peerState(QString::fromLatin1(kQueueState));
        const QJsonObject today = said->value(queue.room->me().id).toObject();
        QJsonObject old = today;
        old.remove("passes");
        said->set(old);
        CHECK(waitUntil([&] { return !artist->client->queues().front().passes; }, 10000), "an older one says nothing of it");
        auto characters = std::make_shared<RenderJob>(*job);
        characters->spec.pass = SdfPath("/Render/characters");
        CHECK(!artist->client->submit(characters, QStringLiteral("Farm queue"), &error) && error.contains("render pass"),
              "and isn't sent a job with one: %s", qPrintable(error));
        said->set(today);
        CHECK(waitUntil([&] { return artist->client->queues().front().passes; }, 10000), "as before");
        error.clear();
    }
    CHECK(artist->client->submit(job, QStringLiteral("Farm queue"), &error), "sent: %s", qPrintable(error));
    CHECK(waitUntil([&] { return !queued.isEmpty(); }, 15000), "queued");
    if (queued.isEmpty()) return;
    const QString id = queued.front();
    // The artist goes: the job is the queue's.
    artist.reset();
    const RenderJobPtr theirs = queue.server->job(id);
    CHECK(theirs && waitUntil([&] { return ended(theirs); }, 30000) && theirs->status == RenderJob::Status::Done,
          "rendered after the artist left: %s", theirs ? theirs->error.c_str() : "no job");
    if (!theirs) return;
    CHECK(std::all_of(theirs->tasks.begin(), theirs->tasks.end(), [](const JobTask& t) { return t.worker == "Node"; }),
          "every task by the node");
    // In the job's own folder under the root.
    const QString folder = QString::fromStdString(job->folderName) + QLatin1Char('/');
    const QString frame1 = root.filePath(folder + QStringLiteral("shots/queue_shot.0001.exr"));
    const QString frame2 = root.filePath(folder + QStringLiteral("shots/queue_shot.0002.exr"));
    if (usdcc::usd::linearExrAvailable()) {
        CHECK(QFileInfo::exists(frame1) && QFileInfo::exists(frame2), "the frames under the root: %s",
              theirs->files.empty() ? "none" : theirs->files.front().c_str());
    }
    CHECK(registered.renderer->total() == 8, "8 tasks rendered once each: %d", registered.renderer->total());

    // Not accepted.
    Artist stranger(*queue.room, QStringLiteral("Stranger"));
    waitUntil([&] { return stranger.client->queues().size() == 1; }, 10000);
    RenderJobPtr other = shotJob(QStringLiteral("<stage>"));
    if (!other) return;
    stranger.client->submit(other, {}, &error);
    CHECK(waitUntil([&] { return !stranger.refused.isEmpty(); }, 10000) && stranger.refused.front().contains("doesn't take"),
          "refused: %s", stranger.refused.isEmpty() ? "nothing" : qPrintable(stranger.refused.front()));
    const std::optional<SentJobInfo> refusedJob = stranger.client->sentJob(QString::fromStdString(other->id));
    CHECK(refusedJob && refusedJob->status == QStringLiteral("refused") && refusedJob->error.contains("doesn't take"),
          "the refusal is kept for the job: %s", refusedJob ? qPrintable(refusedJob->status) : "gone");
    CHECK(queue.server->jobs().size() == 1, "and not queued");
}

// Phase 7: the queue stops mid-job and starts again. Frame 1 was written, two tiles of frame
// 2 were done: neither renders again; the other two tiles do, and the job finishes.
USDCC_TEST(render_queue_restart) {
    Registered registered;
    QTemporaryDir state, root;
    usdcc::peers::Profile artistWho = profile(QStringLiteral("Anna"));
    // Frame 2's last two tiles hang the first time round.
    registered.renderer->hang = [](const RenderTask& task) { return task.frame == 2.0 && task.index % 4 >= 2; };
    auto queue = std::make_unique<Queue>();
    queue->start(state.path(), root.path(), {artistWho.identity.fingerprint()});
    if (!queue->room) return;
    auto node = std::make_unique<Node>(*queue->room, queue->who.identity.fingerprint());
    std::unique_ptr<Room> artistRoom = join(*queue->room, artistWho);
    QTemporaryDir artistFolder;
    RenderQueueClient client(RenderQueueClient::Options{artistFolder.path()});
    client.addRoom(artistRoom.get());
    QString id;
    QObject::connect(&client, &RenderQueueClient::queued, &client, [&id](const QString&, const QString& queued, int) { id = queued; });
    waitUntil([&] { return client.queues().size() == 1 && queue->scheduler->workers().size() == 1; }, 10000);
    RenderJobPtr job = shotJob(QStringLiteral("<stage>"));
    if (!job) return;
    client.submit(job, {});
    CHECK(waitUntil([&] { return !id.isEmpty(); }, 15000), "queued");
    const RenderJobPtr theirs = queue->server->job(id);
    if (!theirs) return;
    CHECK(waitUntil([&] { return theirs->doneTasks() == 6; }, 20000), "frame 1 and half of frame 2 done: %d", theirs->doneTasks());
    QTest::qWait(800);  // saved
    const int frame1Before = registered.renderer->startedFor(1.0);
    const int frame2Before = registered.renderer->startedFor(2.0);
    const QString folder = QString::fromStdString(job->folderName) + QLatin1Char('/');
    const QString frame1 = root.filePath(folder + QStringLiteral("queue_shot.0001.exr"));
    const QDateTime written = QFileInfo(frame1).lastModified();

    // Stopped, and started again from its state.
    artistRoom.reset();
    node.reset();
    queue->stop();
    registered.renderer->hang = nullptr;
    queue = std::make_unique<Queue>();
    queue->start(state.path(), root.path(), {artistWho.identity.fingerprint()});
    const RenderJobPtr restored = queue->server->job(id);
    CHECK(restored != nullptr && restored->doneTasks() == 6, "restored with 6 tasks done: %d", restored ? restored->doneTasks() : -1);
    if (!restored || !queue->room) return;
    node = std::make_unique<Node>(*queue->room, queue->who.identity.fingerprint());
    CHECK(waitUntil([&] { return ended(restored); }, 30000) && restored->status == RenderJob::Status::Done, "finishes: %s",
          restored->error.c_str());
    CHECK(registered.renderer->startedFor(1.0) == frame1Before, "frame 1 isn't rendered again");
    CHECK(registered.renderer->startedFor(2.0) == frame2Before + 2, "only frame 2's two missing tiles: %d more",
          registered.renderer->startedFor(2.0) - frame2Before);
    if (usdcc::usd::linearExrAvailable()) {
        CHECK(QFileInfo(frame1).lastModified() == written, "frame 1's file as it was");
        CHECK(QFileInfo::exists(root.filePath(folder + QStringLiteral("queue_shot.0002.exr"))), "frame 2 written");
    }
    CHECK(QDir(state.filePath(QStringLiteral("tiles/") + id)).isEmpty() || !QDir(state.filePath(QStringLiteral("tiles/") + id)).exists(),
          "its tiles let go");
}

// The artist's "Render done" says how long it took, and names the folder it can open: the
// queue's, as this machine reaches the output root.
USDCC_TEST(render_queue_done_toast) {
    Registered registered;
    if (!usdcc::usd::linearExrAvailable()) return;
    Toasts toasts;
    QTemporaryDir state, root;
    usdcc::peers::Profile artistWho = profile(QStringLiteral("Anna"));
    Queue queue;
    queue.start(state.path(), root.path(), {artistWho.identity.fingerprint()});
    if (!queue.room) return;
    Node node(*queue.room, queue.who.identity.fingerprint());
    std::unique_ptr<Room> artistRoom = join(*queue.room, artistWho);
    QTemporaryDir artistFolder;
    RenderQueueClient client(RenderQueueClient::Options{artistFolder.path()});
    client.addRoom(artistRoom.get());
    waitUntil([&] { return client.queues().size() == 1 && queue.scheduler->workers().size() == 1; }, 10000);
    RenderJobPtr job = shotJob(QStringLiteral("<stage>"));
    if (!job) return;
    client.submit(job, {});
    CHECK(waitUntil([&] { return toasts.titled("Render done on Farm queue").has_value(); }, 30000), "the artist hears it's done");
    const auto done = toasts.titled("Render done on Farm queue");
    if (!done) return;
    const QString folder = root.filePath(QString::fromStdString(job->folderName));
    CHECK(QFileInfo(QString::fromStdString(done->toast->folder)).canonicalFilePath() == QFileInfo(folder).canonicalFilePath(),
          "with the job's folder under the root: '%s'", done->toast->folder.c_str());
    CHECK(done->message.find("2 file(s) in ") != std::string::npos && done->message.find(" s, in ") != std::string::npos,
          "and how long it took: %s", done->message.c_str());
}

// Phase 7: without an output root, the frames come back to the artist.
USDCC_TEST(render_queue_fetch) {
    Registered registered;
    if (!usdcc::usd::linearExrAvailable()) return;
    Toasts toasts;
    QTemporaryDir state, mine;
    usdcc::peers::Profile artistWho = profile(QStringLiteral("Anna"));
    Queue queue;
    queue.start(state.path(), {}, {artistWho.identity.fingerprint()});
    if (!queue.room) return;
    Node node(*queue.room, queue.who.identity.fingerprint());
    std::unique_ptr<Room> artistRoom = join(*queue.room, artistWho);
    QTemporaryDir artistFolder;
    RenderQueueClient client(RenderQueueClient::Options{artistFolder.path()});
    client.addRoom(artistRoom.get());
    QStringList arrived;
    QObject::connect(&client, &RenderQueueClient::framesArrived, &client,
                     [&arrived](const QString&, const QString&, const QStringList& files) { arrived = files; });
    waitUntil([&] { return client.queues().size() == 1 && queue.scheduler->workers().size() == 1; }, 10000);
    CHECK(!client.queues().empty() && !client.queues().front().outputRoot, "a queue that keeps the frames");
    RenderJobPtr job = shotJob(QDir(mine.path()).filePath(QStringLiteral("<stage>")));
    if (!job) return;
    client.submit(job, {});
    // What usdcc.render reports: the job by the id it had here, as the queue sees it.
    const QString mineId = QString::fromStdString(job->id);
    const std::optional<SentJobInfo> sending = client.sentJob(mineId);
    CHECK(sending && sending->id.isEmpty() && sending->queueName == QStringLiteral("Farm queue") &&
              sending->frames.size() == 2 && !client.cancelSent(mineId),
          "sent, not yet queued: no id to cancel by");
    CHECK(waitUntil([&] { return arrived.size() == 2; }, 30000), "both frames came back: %d", int(arrived.size()));
    waitUntil([&] { const auto j = client.sentJob(mineId); return j && j->status == QStringLiteral("done"); }, 10000);
    const std::optional<SentJobInfo> done = client.sentJob(mineId);
    CHECK(done && !done->id.isEmpty() && done->status == QStringLiteral("done") && done->progress == 1.0 &&
              done->files == arrived,
          "done, with the fetched files: %s", done ? qPrintable(done->status) : "gone");
    CHECK(client.sentJobs().size() == 1 && !client.sentJob(QStringLiteral("job-nope")), "only what was sent");
    CHECK(QFileInfo::exists(mine.filePath(QStringLiteral("queue_shot.0001.exr"))) &&
              QFileInfo::exists(mine.filePath(QStringLiteral("queue_shot.0002.exr"))),
          "where the artist wanted them");
    const auto finished = toasts.titled("Render done on Farm queue");
    CHECK(finished && finished->toast->folder.empty(), "the queue's own folder isn't offered");
    const auto frames = toasts.titled("Frames from Farm queue");
    CHECK(frames && QDir::cleanPath(QString::fromStdString(frames->toast->folder)) == QDir::cleanPath(mine.path()),
          "the one they arrived in is: '%s'", frames ? frames->toast->folder.c_str() : "no toast");
    CHECK(waitUntil([&] { return !QDir(state.filePath(QStringLiteral("frames"))).exists() ||
                                 QDir(state.filePath(QStringLiteral("frames"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty(); }),
          "and the queue let go of them");
}

// Phase 8: the Render Queue panel lists the queue's job; Cancel from it goes to the queue.
// Another artist can't cancel it; an admin can.
USDCC_TEST(render_queue_panel_and_permissions) {
    Registered registered;
    registered.renderer->hang = [](const RenderTask&) { return true; };
    QTemporaryDir state, root;
    usdcc::peers::Profile anna = profile(QStringLiteral("Anna"));
    usdcc::peers::Profile ben = profile(QStringLiteral("Ben"));
    usdcc::peers::Profile admin = profile(QStringLiteral("Admin"));
    Queue queue;
    queue.start(state.path(), root.path(), {anna.identity.fingerprint(), ben.identity.fingerprint()}, {admin.identity.fingerprint()});
    if (!queue.room) return;
    Node node(*queue.room, queue.who.identity.fingerprint());
    struct Seat {
        std::unique_ptr<Room> room;
        QTemporaryDir folder;
        std::unique_ptr<RenderQueueClient> client;
        RenderScheduler local;
        std::unique_ptr<RenderQueueSidePanel> panel;
        QStringList denied;
    };
    const auto seat = [&](const usdcc::peers::Profile& who) {
        auto s = std::make_unique<Seat>();
        s->room = join(*queue.room, who);
        s->client = std::make_unique<RenderQueueClient>(RenderQueueClient::Options{s->folder.path()});
        s->client->addRoom(s->room.get());
        Seat* raw = s.get();
        QObject::connect(s->client.get(), &RenderQueueClient::denied, s->client.get(),
                         [raw](const QString&, const QString& reason) { raw->denied.append(reason); });
        s->panel = std::make_unique<RenderQueueSidePanel>(&s->local, nullptr, s->client.get());
        return s;
    };
    auto annaSeat = seat(anna);
    auto benSeat = seat(ben);
    auto adminSeat = seat(admin);
    waitUntil([&] { return annaSeat->client->queues().size() == 1 && queue.scheduler->workers().size() == 1; }, 10000);

    RenderJobPtr job = shotJob(QStringLiteral("<stage>"));
    if (!job) return;
    annaSeat->client->submit(job, {});
    CHECK(waitUntil([&] { return queue.server->jobs().size() == 1 && queue.server->jobs().front().status == u"running"; }, 15000),
          "the queue renders it");
    if (queue.server->jobs().empty()) return;
    const QString id = queue.server->jobs().front().id;

    // In each artist's panel, under the queue's name.
    const auto queueRow = [](RenderQueueSidePanel& panel) -> QTreeWidgetItem* {
        QTreeWidget* tree = panel.tree();
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* heading = tree->topLevelItem(i);
            if (heading->text(0) == QStringLiteral("On Farm queue") && heading->childCount() == 1) return heading->child(0);
        }
        return nullptr;
    };
    CHECK(waitUntil([&] { return queueRow(*benSeat->panel) && queueRow(*benSeat->panel)->text(1) == QStringLiteral("Rendering"); }, 10000),
          "Ben's panel lists Anna's job on the queue, rendering");
    QTreeWidgetItem* row = queueRow(*benSeat->panel);
    if (!row) return;
    CHECK(row->text(0).startsWith(QStringLiteral("queue_shot")), "by its title: %s", qPrintable(row->text(0)));
    const auto clickCancel = [](RenderQueueSidePanel& panel, QTreeWidgetItem* item) {
        panel.tree()->setCurrentItem(item);
        item->setSelected(true);
        auto* cancel = panel.findChild<QPushButton*>(QStringLiteral("renderQueueCancel"));
        CHECK(cancel && cancel->isEnabled(), "Cancel is there");
        if (cancel) cancel->click();
    };
    clickCancel(*benSeat->panel, row);
    CHECK(waitUntil([&] { return !benSeat->denied.isEmpty(); }, 10000), "Ben may not cancel Anna's job");
    CHECK(queue.server->job(id)->status == RenderJob::Status::Running, "it renders on");

    CHECK(waitUntil([&] { return queueRow(*adminSeat->panel) != nullptr; }, 10000), "the admin's panel lists it");
    clickCancel(*adminSeat->panel, queueRow(*adminSeat->panel));
    CHECK(waitUntil([&] { return queue.server->job(id)->status == RenderJob::Status::Cancelled; }, 10000), "the admin cancels it");
    CHECK(waitUntil([&] { return queueRow(*annaSeat->panel) && queueRow(*annaSeat->panel)->text(1) == QStringLiteral("Cancelled"); }, 10000),
          "and Anna's panel says so");
    CHECK(adminSeat->denied.isEmpty(), "the admin wasn't told no");

    // Anna's own: Retry, then Cancel.
    annaSeat->client->retry(annaSeat->client->jobs().front().key);
    CHECK(waitUntil([&] { return queue.server->job(id)->status == RenderJob::Status::Running; }, 10000), "Anna retries her own");
    CHECK(waitUntil([&] { return queueRow(*annaSeat->panel) && queueRow(*annaSeat->panel)->text(1) == QStringLiteral("Rendering"); }, 10000),
          "her panel says it renders again");
    clickCancel(*annaSeat->panel, queueRow(*annaSeat->panel));
    CHECK(waitUntil([&] { return queue.server->job(id)->status == RenderJob::Status::Cancelled; }, 10000), "and cancels it");
}

// Phase 9: the page on the web port: the guests' link shows the jobs and their tasks as they
// change; Cancel needs the token. The page and usdcc.css are served from the folder.
USDCC_TEST(render_queue_web_page) {
    Registered registered;
    registered.renderer->hang = [](const RenderTask& task) { return task.frame == 2.0; };
    QTemporaryDir state, root, page;
    QFile::copy(QStringLiteral(USDCC_SOURCE_DIR "/src/cpp/node/web/index.html"), page.filePath(QStringLiteral("index.html")));
    QFile::copy(QStringLiteral(USDCC_SOURCE_DIR "/src/cpp/ui/resources/theme/usdcc.css"), page.filePath(QStringLiteral("usdcc.css")));
    usdcc::peers::Profile anna = profile(QStringLiteral("Anna"));
    Queue queue;
    queue.start(state.path(), root.path(), {anna.identity.fingerprint()});
    if (!queue.room) return;
    Node node(*queue.room, queue.who.identity.fingerprint());

    usdcc::node::QueueWebOptions options;
    options.name = QStringLiteral("Farm queue");
    options.address = QHostAddress(QHostAddress::LocalHost);
    options.pageDirectory = page.path();
    options.token = usdcc::node::QueueWeb::makeToken();
    options.accent = QStringLiteral("#ff8800");
    options.previewIntervalMs = 0;
    usdcc::node::QueueWeb web(queue.server.get(), queue.scheduler.get(), queue.network.get(), options);
    QString error;
    CHECK(web.start(&error), "serving: %s", qPrintable(error));
    if (!web.room()) return;
    CHECK(web.link(QStringLiteral("127.0.0.1")).toString().contains(QStringLiteral("#s=")), "a guests' link");

    // The page and the stylesheet, over HTTP.
    QNetworkAccessManager http;
    const auto get = [&](const QString& path) {
        QNetworkReply* reply = http.get(QNetworkRequest(QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(web.room()->port()).arg(path))));
        waitUntil([reply] { return reply->isFinished(); });
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        return body;
    };
    CHECK(get(QStringLiteral("/")).contains("org.usdcc.render/queue-web"), "the page at /");
    CHECK(get(QStringLiteral("/usdcc.css")).contains("--surface-panel"), "usdcc.css beside it");

    // A job, and a page looking at it.
    std::unique_ptr<Room> annaRoom = join(*queue.room, anna);
    QTemporaryDir annaFolder;
    RenderQueueClient client(RenderQueueClient::Options{annaFolder.path()});
    client.addRoom(annaRoom.get());
    waitUntil([&] { return client.queues().size() == 1 && queue.scheduler->workers().size() == 1; }, 10000);
    RenderJobPtr job = shotJob(QStringLiteral("<stage>"));
    if (!job) return;
    client.submit(job, {});
    CHECK(waitUntil([&] { return queue.server->jobs().size() == 1; }, 15000), "queued");
    if (queue.server->jobs().empty()) return;
    const QString id = queue.server->jobs().front().id;

    RawMember browser(QStringLiteral("http://127.0.0.1:%1").arg(web.room()->port()));
    CHECK(browser.hello(*web.room(), web.room()->guestSecret(), QStringLiteral("Producer")) && browser.find("room", "welcome"),
          "the page joins with the guests' link");
    const QString channel = QString::fromLatin1(usdcc::node::kQueueWebChannel);
    const auto latest = [&]() -> QJsonObject {
        for (auto it = browser.frames.crbegin(); it != browser.frames.crend(); ++it) {
            if (it->channel == channel && (it->type == u"snapshot" || it->type == u"state")) return it->body;
        }
        return {};
    };
    CHECK(waitUntil([&] { return !latest()["jobs"].toArray().isEmpty(); }, 10000), "it gets the queue's jobs");
    const QJsonObject first = latest();
    CHECK(first["queue"].toString() == QStringLiteral("Farm queue") && first["accent"].toString() == QStringLiteral("#ff8800") &&
              first["actions"].toBool(),
          "the queue's name, its accent, and that actions take a token");
    CHECK(waitUntil([&] {
              const QJsonArray jobs = latest()["jobs"].toArray();
              return !jobs.isEmpty() && jobs.first().toObject()["tasks"].toArray().size() == 8 &&
                     jobs.first().toObject()["done"].toInt() == 4;
          },
                    15000),
          "and its 8 tasks, as they change: frame 1's done");
    CHECK(waitUntil([&] { return browser.find(channel, QStringLiteral("preview")) != nullptr; }, 10000), "a preview of frame 1");
    if (const auto* preview = browser.find(channel, QStringLiteral("preview"))) {
        CHECK(preview->bytes.startsWith("\x89PNG"), "as a PNG");
    }
    bool nodesListed = false;
    for (const QJsonValue& n : latest()["nodes"].toArray()) nodesListed = nodesListed || n.toObject()["name"].toString() == u"Node";
    CHECK(nodesListed, "and the nodes");

    // Cancel: without the token, then with it.
    const auto result = [&]() -> QJsonObject {
        for (auto it = browser.frames.crbegin(); it != browser.frames.crend(); ++it) {
            if (it->channel == channel && it->type == u"result") return it->body;
        }
        return {};
    };
    browser.sendText(channel, QStringLiteral("cancel"), {{"id", id}, {"token", QStringLiteral("guess")}});
    CHECK(waitUntil([&] { return result().contains("ok"); }, 10000) && !result()["ok"].toBool(), "refused without the token");
    CHECK(queue.server->job(id)->status == RenderJob::Status::Running, "and it renders on");
    browser.frames.clear();
    browser.sendText(channel, QStringLiteral("cancel"), {{"id", id}, {"token", options.token}});
    CHECK(waitUntil([&] { return result()["ok"].toBool(); }, 10000), "cancelled with it");
    CHECK(queue.server->job(id)->status == RenderJob::Status::Cancelled, "on the queue");
    CHECK(usdcc::node::QueueWeb::tokenMatches(QStringLiteral("abc"), QStringLiteral("abc")) &&
              !usdcc::node::QueueWeb::tokenMatches(QStringLiteral("abc"), QStringLiteral("abd")) &&
              !usdcc::node::QueueWeb::tokenMatches({}, {}),
          "tokens");
}

// The panel's frames (docs/done/FINAL_RENDER.md §5.2): a job renders into a folder of its own;
// a double-clicked frame is read from its file into the preview, and stays there; jobs and
// frames have their menus.
USDCC_TEST(render_queue_panel_frames) {
    TestSettings settings;
    defineFinalRenderSettings();
    QTemporaryDir out;
    usdcc::core::Settings::instance().setValue("FinalRender/outputFolder", out.path().toStdString());
    Registered registered;

    UsdStageRefPtr stage = UsdStage::CreateInMemory("queue_shot.usda");
    stage->SetStartTimeCode(1);
    stage->SetEndTimeCode(2);
    UsdGeomCamera camera = UsdGeomCamera::Define(stage, SdfPath("/World/Cam"));
    UsdGeomXformCommonAPI(camera).SetTranslate(GfVec3d(0, 0, 10));
    const SdfPath settingsPath = createRenderSettings(stage);
    const UsdPrim prim = stage->GetPrimAtPath(settingsPath);
    UsdRenderSettings(prim).GetResolutionAttr().Set(GfVec2i(32, 16));
    setJobOption(prim, jobattr::renderer, VtValue(std::string("test.queue")));
    JobRequest request;
    request.stage = stage;
    request.settings = settingsPath;
    request.frames = JobRequest::Frames::Range;
    request.dispatch = PeerDispatch{};
    std::string error;
    RenderJobPtr job = makeRenderJob(request, &error);
    CHECK(job != nullptr, "a job: %s", error.c_str());
    if (!job) return;
    CHECK(!job->folderName.empty() && job->folderName.rfind("queue_shot_", 0) == 0, "a folder of its own: %s",
          job->folderName.c_str());

    RenderScheduler scheduler;
    scheduler.addWorker(std::make_shared<LocalWorker>());
    RenderQueueSidePanel panel(&scheduler);
    scheduler.submit(job);
    CHECK(waitUntil([&] { return ended(job); }, 20000) && job->status == RenderJob::Status::Done, "rendered: %s",
          job->error.c_str());
    if (!usdcc::usd::linearExrAvailable()) return;
    const QString folder = out.filePath(QString::fromStdString(job->folderName));
    CHECK(QFileInfo::exists(QDir(folder).filePath("queue_shot_RenderSettings.0001.exr")) ||
              !QDir(folder).entryList({"*.0001.exr"}).isEmpty(),
          "frame 1 in the job's folder: %s", job->files.empty() ? "none" : job->files.front().c_str());
    CHECK(QDir::cleanPath(QString::fromStdString(RenderScheduler::outputFolder(*job))) == QDir::cleanPath(folder),
          "the job's folder is its output folder");
    CHECK(panel.followsNewest(), "following the newest frame at first");

    // A frame read back from its file.
    const LoadedFrame read = loadFrameFile(QString::fromStdString(job->files.front()), 0);
    CHECK(read.linear && read.image.size() == QSize(32, 16) && read.error.isEmpty(), "an EXR read back: %s",
          qPrintable(read.error));

    // Double-click frame 2: from its file, and it stays.
    QTreeWidgetItem* jobItem = panel.tree()->topLevelItem(0);
    if (!jobItem || jobItem->childCount() != 2) {
        CHECK(false, "the job with its two frames in the tree");
        return;
    }
    QString shownError = QStringLiteral("none yet");
    int shownFrame = -1;
    QObject::connect(&panel, &RenderQueueSidePanel::frameFileShown, &panel,
                     [&](const QString&, int frame, const QString& why) {
                         shownFrame = frame;
                         shownError = why;
                     });
    Q_EMIT panel.tree()->itemDoubleClicked(jobItem->child(1), 0);
    CHECK(waitUntil([&] { return shownFrame >= 0; }, 10000) && shownFrame == 1 && shownError.isEmpty(),
          "frame 2 read from its file: %s", qPrintable(shownError));
    CHECK(!panel.followsNewest(), "a double-click stops following the newest frame");
    CHECK(panel.preview()->image().size() == QSize(32, 16), "in the preview");
    CHECK(panel.previewLabel()->text().contains(QStringLiteral("0002")), "named: %s", qPrintable(panel.previewLabel()->text()));

    // The menus.
    const auto texts = [](QMenu* menu) {
        QStringList result;
        for (QAction* action : menu->actions()) {
            result.append(action->text());
            if (action->menu()) {
                for (QAction* sub : action->menu()->actions()) result.append(QStringLiteral("> ") + sub->text());
            }
        }
        return result;
    };
    QMenu jobMenu;
    panel.fillMenu(&jobMenu, jobItem);
    const QStringList jobTexts = texts(&jobMenu);
    for (const char* entry : {"Show Newest Frame", "Copy Folder Path", "Remove", "Remove and Delete Files…"}) {
        CHECK(jobTexts.contains(QString::fromUtf8(entry)), "the job's menu has %s: %s", entry, qPrintable(jobTexts.join(" | ")));
    }
    // The file manager by its name here (Explorer, Finder).
    CHECK(jobTexts.contains(QStringLiteral("Open in %1").arg(usdcc::ui::fileManagerName())), "the job's menu opens its folder: %s",
          qPrintable(jobTexts.join(" | ")));
    QMenu frameMenu;
    panel.fillMenu(&frameMenu, jobItem->child(0));
    const QStringList frameTexts = texts(&frameMenu);
    for (const char* entry : {"Show in Preview", "Open in Default App", "Open in Viewer", "Copy Path", "Copy Image", "Share",
                              "> Join a chat room in the Peers panel to share"}) {
        CHECK(frameTexts.contains(QString::fromUtf8(entry)), "the frame's menu has %s: %s", entry,
              qPrintable(frameTexts.join(" | ")));
    }
    CHECK(frameTexts.contains(usdcc::ui::showInFileManagerText()), "the frame's menu shows its file: %s",
          qPrintable(frameTexts.join(" | ")));

    // Open in Viewer's command line.
    CHECK(viewerCommand(QStringLiteral("\"C:/Program Files/DJV/djv.exe\" --seq {sequence}"), "a/b.0001.exr", "a/b.####.exr") ==
              QStringList({"C:/Program Files/DJV/djv.exe", "--seq", QDir::toNativeSeparators("a/b.####.exr")}),
          "{sequence} filled in");
    CHECK(viewerCommand(QStringLiteral("mrv"), "a/b.exr", "a/b.exr") == QStringList({"mrv", QDir::toNativeSeparators("a/b.exr")}),
          "the file last without a placeholder");
    CHECK(viewerCommand(QStringLiteral("  "), "a/b.exr", "a/b.exr").isEmpty(), "none set: nothing");
}

// The preview's AOVs (docs/done/FINAL_RENDER.md §5.2): a job with color and depth lists both; depth
// is read from its EXR layer and shown as data; the choice stays for a frame picked by hand.
USDCC_TEST(render_queue_panel_aovs) {
    // Where each AOV is: a PNG of its own, or a layer of the product's EXR.
    RenderJob paths;
    paths.frames = {1.0};
    paths.stageName = "s";
    paths.settingsName = "t";
    paths.spec.options.output = "/out/<product>_<aov>.exr";
    paths.spec.products = {{SdfPath(), "A", {}, {{"color", "color", {}}, {"depth", "depth", {}}}},
                           {SdfPath(), "B", {}, {{"color", "color", {}}}}};
    AovSource exrDepth = aovSource(paths, 0, 0, 1);
    AovSource exrB = aovSource(paths, 0, 1, 0);
    CHECK(exrDepth.file.contains(QStringLiteral("A_")) && exrDepth.layer == QStringLiteral("depth"), "EXR: depth is A's layer: %s %s",
          qPrintable(exrDepth.file), qPrintable(exrDepth.layer));
    CHECK(exrB.file.contains(QStringLiteral("B_")) && exrB.layer.isEmpty(), "B's color: its file's plain channels");
    paths.spec.options.format = "png";
    paths.spec.options.output = "/out/<product>_<aov>.png";
    const AovSource pngDepth = aovSource(paths, 0, 0, 1);
    CHECK(pngDepth.file.endsWith(QStringLiteral("A_depth.png")) && pngDepth.layer.isEmpty(), "PNG: a file of its own: %s",
          qPrintable(pngDepth.file));
    CHECK(aovSource(paths, 0, 1, 0).file.endsWith(QStringLiteral("B_color.png")), "B's after A's two");
    CHECK(aovSource(paths, 0, 1, 1).file.isEmpty() && aovSource(paths, 0, 2, 0).file.isEmpty(), "none past the end");

    // Data spread over black to white.
    LoadedFrame data{QImage(2, 1, QImage::Format_RGBA32FPx4), true, {}};
    reinterpret_cast<float*>(data.image.scanLine(0))[0] = 2.0f;
    reinterpret_cast<float*>(data.image.scanLine(0))[4] = 12.0f;
    for (int c : {1, 2}) {
        reinterpret_cast<float*>(data.image.scanLine(0))[c] = 2.0f;
        reinterpret_cast<float*>(data.image.scanLine(0))[4 + c] = 12.0f;
    }
    const QImage spread = dataDisplayImage(data);
    CHECK(qRed(spread.pixel(0, 0)) == 0 && qRed(spread.pixel(1, 0)) == 255 && qAlpha(spread.pixel(0, 0)) == 255,
          "2 to 12 as black to white: %d %d", qRed(spread.pixel(0, 0)), qRed(spread.pixel(1, 0)));

    if (!usdcc::usd::linearExrAvailable()) return;
    TestSettings settings;
    defineFinalRenderSettings();
    QTemporaryDir out;
    usdcc::core::Settings::instance().setValue("FinalRender/outputFolder", out.path().toStdString());
    Registered registered;

    UsdStageRefPtr stage = UsdStage::CreateInMemory("aov_shot.usda");
    UsdGeomCamera camera = UsdGeomCamera::Define(stage, SdfPath("/World/Cam"));
    UsdGeomXformCommonAPI(camera).SetTranslate(GfVec3d(0, 0, 10));
    const SdfPath settingsPath = createRenderSettings(stage);
    const UsdPrim prim = stage->GetPrimAtPath(settingsPath);
    UsdRenderSettings(prim).GetResolutionAttr().Set(GfVec2i(32, 16));
    setJobOption(prim, jobattr::renderer, VtValue(std::string("test.queue")));
    SdfPathVector products;
    UsdRenderSettings(prim).GetProductsRel().GetTargets(&products);
    CHECK(!products.empty(), "a product");
    if (products.empty()) return;
    UsdRenderVar depth = UsdRenderVar::Define(stage, products.front().AppendChild(TfToken("depth")));
    depth.CreateSourceNameAttr().Set(std::string("depth"));
    depth.CreateDataTypeAttr().Set(SdfValueTypeNames->Float.GetAsToken());
    UsdRenderProduct(stage->GetPrimAtPath(products.front())).GetOrderedVarsRel().AddTarget(depth.GetPath());

    JobRequest request;
    request.stage = stage;
    request.settings = settingsPath;
    request.dispatch = PeerDispatch{};
    std::string error;
    RenderJobPtr job = makeRenderJob(request, &error);
    CHECK(job != nullptr, "a job: %s", error.c_str());
    if (!job) return;
    RenderScheduler scheduler;
    scheduler.addWorker(std::make_shared<LocalWorker>());
    RenderQueueSidePanel panel(&scheduler);
    scheduler.submit(job);
    CHECK(waitUntil([&] { return ended(job); }, 20000) && job->status == RenderJob::Status::Done, "rendered: %s", job->error.c_str());
    QApplication::processEvents();

    QComboBox* aov = panel.previewAov();
    CHECK(aov && aov->count() == 2 && aov->itemText(0) == QStringLiteral("color") && aov->itemText(1) == QStringLiteral("depth"),
          "the preview lists color and depth: %d", aov ? aov->count() : -1);
    CHECK(aov && !aov->isHidden(), "and shows the list");
    if (!aov || aov->count() != 2) return;
    // The color: R, G and B differ at the bottom right (x, y, the frame).
    const QImage color = panel.preview()->image();
    CHECK(!color.isNull(), "the color shows");

    QString shownError = QStringLiteral("none yet");
    QObject::connect(&panel, &RenderQueueSidePanel::frameFileShown, &panel,
                     [&](const QString&, int, const QString& why) { shownError = why; });
    aov->setCurrentIndex(1);
    CHECK(waitUntil([&] { return shownError != QStringLiteral("none yet"); }, 10000) && shownError.isEmpty(),
          "depth read from its layer: %s", qPrintable(shownError));
    const QImage shown = panel.preview()->image();
    const QRgb right = shown.isNull() ? 0 : shown.pixel(shown.width() - 1, shown.height() - 1);
    CHECK(!shown.isNull() && qRed(right) == qGreen(right) && qGreen(right) == qBlue(right) && qRed(right) > 200,
          "depth as gray, the gradient's R: %d %d %d", qRed(right), qGreen(right), qBlue(right));
    CHECK(panel.followsNewest(), "picking an AOV keeps following");

    // A frame picked by hand: the same AOV.
    shownError = QStringLiteral("none yet");
    panel.showFrameFile(QString::fromStdString(job->id), 0);
    CHECK(waitUntil([&] { return shownError != QStringLiteral("none yet"); }, 10000) && shownError.isEmpty() &&
              aov->currentText() == QStringLiteral("depth"),
          "double-clicked: still depth (%s)", qPrintable(shownError));
}

// The Swarm panel shows a queue server as a queue, not as an instance that takes no jobs,
// and says whether its own machine renders (usdcc_node queue --render).
USDCC_TEST(render_queue_swarm_panel) {
    Registered registered;
    enum {
        Name,
        Takes,
        Renderers,
        Status
    };
    for (const bool renders : {false, true}) {
        QTemporaryDir state;
        Queue queue;
        queue.distribute = renders ? "both" : "peers";
        queue.start(state.path(), {}, {});
        if (!queue.room) return;
        Artist artist(*queue.room, QStringLiteral("Anna"));
        RenderScheduler scheduler;
        QTemporaryDir folder;
        RenderNetworkOptions options;
        options.folder = folder.path();
        options.scheduler = &scheduler;
        options.isNode = [] { return false; };
        RenderNetwork network(std::move(options));
        network.addRoom(artist.room.get());

        SwarmSidePanel panel(&network, nullptr);
        const auto row = [&panel]() -> QTreeWidgetItem* {
            QTreeWidgetItem* room = panel.tree()->topLevelItem(0);
            for (int i = 0; room && i < room->childCount(); ++i) {
                if (room->child(i)->text(Name) == QStringLiteral("Farm queue")) return room->child(i);
            }
            return nullptr;
        };
        CHECK(waitUntil([&] { return row() && row()->text(Renderers) != QStringLiteral("None"); }, 10000),
              "the queue is a member with renderers");
        if (!row()) return;
        CHECK(row()->text(Takes) == QStringLiteral("No"), "without the queues, it reads as any instance: %s",
              qPrintable(row()->text(Takes)));

        panel.setQueues(artist.client.get());
        CHECK(waitUntil([&] { return row() && row()->text(Takes) == QStringLiteral("Queue"); }, 10000), "with them, it is a queue");
        CHECK(waitUntil([&] { return !artist.client->queues().empty() && artist.client->queues().front().renders == renders; }, 10000),
              "that says whether it renders");
        CHECK(waitUntil([&] { return row() && row()->text(Status).contains(renders ? QStringLiteral("renders its jobs itself") : QStringLiteral("hands its jobs")); }, 10000),
              "the status says so: %s", qPrintable(row() ? row()->text(Status) : QString()));
        CHECK((row()->text(Renderers) == QStringLiteral("None")) == !renders, "renderers only for one that renders: %s",
              qPrintable(row()->text(Renderers)));
        CHECK(row()->toolTip(Takes).contains(QStringLiteral("Queue: Farm queue")), "the tooltip names where to pick it: %s",
              qPrintable(row()->toolTip(Takes)));
    }
}
