#!/usr/bin/env python3
"""Fake-only 35s Wayland render matrix; never reads live settings or joins Zoom.

Usage: gui_stalls.py BINARY NEW_OUTPUT_DIR [basic+vulkan]
Requires Hyprland 0.56 Lua dispatchers. Targets only each child window by address.
"""
import os,subprocess,json,time,pathlib,sys
binary=str(pathlib.Path(sys.argv[1]).resolve()); out=pathlib.Path(sys.argv[2]).resolve();out.mkdir(parents=True,exist_ok=False)
env=os.environ.copy();env.update(XDG_RUNTIME_DIR='/run/user/1000',WAYLAND_DISPLAY='wayland-1',QT_QPA_PLATFORM='wayland',QT_NO_GLIB='1')
instances=json.loads(subprocess.check_output(['hyprctl','instances','-j'],env=env));env['HYPRLAND_INSTANCE_SIGNATURE']=next(i['instance'] for i in instances if i['wl_socket']=='wayland-1')
def hypr(*args):
 r=subprocess.run(['hyprctl',*args],env=env,text=True,capture_output=True)
 if r.returncode: raise RuntimeError(str(args)+': '+r.stdout+r.stderr)
 return r.stdout
configs=[('basic','vulkan'),('basic','opengl'),('threaded','vulkan'),('threaded','opengl')]
if len(sys.argv)>3:
 selected=tuple(sys.argv[3].split('+'))
 assert selected in configs, 'unsupported render configuration'
 configs=[selected]
for loop,api in configs:
 for size in ['floating','maximized']:
  run=out/f'{loop}-{api}-{size}';run.mkdir(exist_ok=True)
  e=env|dict(XDG_CONFIG_HOME=str(run/'config'),XDG_STATE_HOME=str(run/'state'),QSG_RENDER_LOOP=loop,QSG_RHI_BACKEND=api,OMAROOM_GUI_STRESS='1',OMAROOM_GUI_TRACE='1',OMAROOM_PERF_SCENARIO='two',OMAROOM_FAKE_PATTERN='1',OMAROOM_PERF_SIZE='1536x851',OMAROOM_PERF_EXIT_MS='35000')
  with open(run/'output.log','w') as log:
   p=subprocess.Popen([binary,'--fake','--auto-join'],env=e,stdout=log,stderr=log)
   try:
    deadline=time.monotonic()+10
    while time.monotonic()<deadline:
     own=[c for c in json.loads(hypr('clients','-j')) if c['pid']==p.pid]
     if own:break
     if p.poll() is not None: raise RuntimeError('early exit')
     time.sleep(.1)
    if not own: raise RuntimeError('no window')
    addr='address:'+own[0]['address']
    hypr('dispatch',f'hl.dsp.window.float({{action="set",window="{addr}"}})')
    hypr('dispatch',f'hl.dsp.window.resize({{x=1536,y=851,relative=false,window="{addr}"}})')
    if size=='maximized': hypr('dispatch',f'hl.dsp.window.fullscreen({{mode="maximized",action="set",window="{addr}"}})')
    time.sleep(1)
    (run/'monitors.json').write_text(hypr('monitors','-j'))
    actual=[c for c in json.loads(hypr('clients','-j')) if c['pid']==p.pid]
    (run/'window.json').write_text(json.dumps([{k:c[k] for k in ['size','floating','fullscreen','pid','monitor']} for c in actual]))
    p.wait(timeout=40)
    print(run.name,'exit',p.returncode,flush=True)
   finally:
    if p.poll() is None:
     p.terminate()
     try:p.wait(timeout=5)
     except subprocess.TimeoutExpired:p.kill();p.wait()
    assert not [c for c in json.loads(hypr('clients','-j')) if c['pid']==p.pid], 'window not closed'
