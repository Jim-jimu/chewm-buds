"""Exercise the actual C++ detector and the local Node to Python recording path."""
from pathlib import Path
import argparse
import csv
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[1]

def detector(work):
    # Reuse the sketch's code verbatim. Only millis() and Serial need host substitutes.
    fw = (ROOT/'firmware/chew_feedback_main/chew_feedback_main.ino').read_text(encoding='utf-8')
    def block(start, end):
        pos=fw.index(start)
        return fw[pos:fw.index(end, pos)]
    cpp = """
#include <cassert>
#include <cstdint>
static uint32_t clockMs;
uint32_t millis() { return clockMs; }
struct Debug { template<class... T> void printf(T...) {} } Serial;
""" + block('const float CHEW_MAG_THRESHOLD', '// Haptic tuning.') + block('uint32_t lastChewMs =', 'void stopAudioStream();') + block('uint32_t cooldownRemainingMs(', 'void logSensorSample(') + """
bool sample(uint32_t at, float mag, float change) {
    clockMs = at;
    return chewDetected(AccelSample{0,0,0,mag,change});
}
void resetState() {
    lastMag = lastChewMs = lastChewPeakMs = motionRejectUntilMs = 0;
    clearChewPeaks();
}
int main() {
    for (unsigned gap=100; gap<=1200; gap++) {
        resetState();
        assert(!sample(4000, .5f, .12f));
        assert(!sample(4050, .01f, .02f));
        bool cue = sample(4000+gap, .55f, .12f);
        assert(cue == (gap>=320 && gap<=900));
        if (gap < 320) assert(chewPeakTimes[0] == 4000);
        if (gap > 900) assert(chewPeakTimes[0] == 4000+gap);
    }
    resetState();
    assert(!sample(4000,.5f,.12f));
    assert(!sample(4050,.01f,.02f));
    assert(sample(4500,.5f,.12f));
    assert(!sample(4900,.6f,.12f));
    assert(!sample(5300,.7f,.12f));
    assert(chewPeakCount == 0);
    assert(!sample(6250,.01f,.02f));
    assert(!sample(6300,.5f,.12f));
    assert(!sample(6400,1.4f,.12f));
    assert(!sample(6900,.5f,.12f));
    assert(!sample(7400,.65f,.12f));
    assert(chewPeakCount == 0);
    assert(!sample(7600,.01f,.02f));
    assert(!sample(7650,.6f,.01f));
    assert(chewPeakCount == 0);
}
"""
    (work/'detect.cpp').write_text(cpp,encoding='utf-8')
    exe=work/'detect'
    subprocess.run([os.getenv('CXX','c++'),'-std=c++11',str(work/'detect.cpp'),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
    print('Detector passed 1,101 peak spacings, cooldown, motion rejection and rise tests.')

def pipeline(work):
    for folder in ['server', 'analysis']:
        (work/folder).mkdir()
    shutil.copy(ROOT/'server/bgm_server.js',work/'server')
    shutil.copy(ROOT/'analysis/process_data.py',work/'analysis')
    with socket.socket() as s:
        s.bind(('127.0.0.1',0))
        port=s.getsockname()[1]
    env=dict(os.environ,HOST="127.0.0.1",PORT=str(port))
    server=subprocess.Popen(['node','server/bgm_server.js'],cwd=work,env=env,stdout=subprocess.DEVNULL)
    base=f'http://127.0.0.1:{port}'
    def send(route,ms):
        payload=dict(elapsedMs=ms,clientMs=10000+ms,mag=0.45,jerk=0.12,hapticMode='V2',audioTrack='Test',audioMode='local',streamHost='discard-local-address',pcmGainPercent=10)
        request=urllib.request.Request(base+'/experiment/'+route, data=json.dumps(payload).encode(), headers={'Content-Type':'application/json'})
        with urllib.request.urlopen(request, timeout=3) as response:
            assert json.load(response)['ok']
    try:
        for retry in range(100):
            try:
                with socket.create_connection(('127.0.0.1',port),timeout=.1):
                    break
            except OSError:
                time.sleep(.05)
        with urllib.request.urlopen(base+'/pcm/tone',timeout=3) as audio:
            assert any(audio.read(512))
        for times in ([10,2500,5000],[1500]):
            send('start',0)
            for ms in (0,1000,2000,3000,4000,5000):
                send('imu',ms)
                for t in times:
                    if ms<=t<ms+1000:
                        send('chew',t)
            send('stop',5500)
            time.sleep(.025)
    finally:
        server.terminate()
        server.wait(timeout=5)
    logs=sorted((work/'server/experiment_logs').glob('exp_*'))
    assert len(logs)==2
    for folder,count in zip(logs,[3,1]):
        report=json.loads((folder/'summary.json').read_text())
        assert report['chewCount']==count and 'clientIp' not in report
        assert 'streamHost' not in report['startPayload']
        with (folder/'chew_events.csv').open() as fp:
            assert len(list(csv.DictReader(fp)))==count
    # Run without site packages so the test is independent of optional plotting tools.
    subprocess.run([sys.executable,'-S','analysis/process_data.py'],cwd=work,check=True,stdout=subprocess.DEVNULL)
    page=(work/'analysis/chew_analysis_dashboard.html').read_text(encoding='utf-8')
    assert 'discard-local-address' not in page and all(p.name in page for p in logs)
    records=json.JSONDecoder().raw_decode(page.split('const EXPERIMENT_DATA = ',1)[1])[0]
    assert [r['metrics']['chew_count'] for r in records.values()]==[3,1]
    assert abs(next(iter(records.values()))['metrics']['avg_interval'] - 2.495)<1e-6
    print('PCM test stream, two recording sessions and Python dashboard passed.')

if __name__=='__main__':
    ap=argparse.ArgumentParser()
    ap.add_argument('--pipeline-only',action='store_true',help='Skip the host C++ compiler')
    args=ap.parse_args()
    with tempfile.TemporaryDirectory(prefix='chewm-test-') as temp:
        work=Path(temp)
        if not args.pipeline_only:
            detector(work)
        pipeline(work)
