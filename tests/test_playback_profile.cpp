#include "render/playback_profile.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <cassert>
#include <thread>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    using namespace vcs::profile;
    qunsetenv("VCS_PROFILE_DIR");
    { Session off; assert(!enabled); }
    QTemporaryDir dir;
    assert(dir.isValid());
    qputenv("VCS_PROFILE_DIR", dir.path().toLocal8Bit());
    {
        Session run;
        assert(enabled);
        std::thread decoder([] {
            worker = 7;
            for (int i=1; i<=100; ++i) record(hdrCpu, worker, 1000*i);
            count(mapped);
            D3D11_TEXTURE2D_DESC desc{};
            desc.BindFlags = D3D11_BIND_DECODER;
            desc.Width = 3840;
            desc.Height = 2176;
            surface(worker, desc);
        });
        count(taken, 7);
        count(queueDrops, 7);
        accepted(7, 0, false);
        accepted(7, 0, false);
        accepted(7, 100, true);
        accepted(7, 200, false);
        accepted(8, 0, false);
        presentResult(DXGI_ERROR_WAS_STILL_DRAWING, true, start());
        decoder.join();
    }
    assert(!enabled);
    QFile file(dir.filePath(QStringLiteral("gpu-%1.jsonl").arg(app.applicationPid())));
    assert(file.open(QIODevice::ReadOnly));
    const auto data = QJsonDocument::fromJson(file.readAll().trimmed().split('\n').last()).object();
    assert(data["final"].toBool());
    const auto cold = data["cold"].toObject();
    const auto row = cold["8"].toObject();
    assert(row["mapped"].toInt() == 1 && row["presented"].toInt() == 2);
    assert(row["synthesized"].toInt() == 1 && row["queueDropPct"].toDouble() == 50);
    assert(row["bindFlags"].toInt() == D3D11_BIND_DECODER);
    assert(row["pool"].toString() == "3840x2176");
    const auto duration = row["hdrCpu"].toObject();
    assert(duration["n"].toInt() == 100 && duration["max"].toDouble() == 100);
    assert(duration["p50"].toDouble() >= 50 && duration["p50"].toDouble() < 54);
    assert(duration["p95"].toDouble() >= 95 && duration["p99"].toDouble() >= 99);
    assert(cold["all"].toObject()["presentBusy"].toInt() == 1);
    assert(!cold["all"].toObject().contains("presented"));
}
