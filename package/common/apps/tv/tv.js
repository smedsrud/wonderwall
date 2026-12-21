// TV applet: plays src= in a <video> and keeps it playing. A stream that
// fails, ends or stands still is loaded again, after 2, 4, 8 ... 60 seconds;
// while it is not playing, the cell says why (the channel's name and the
// state, in the wall's text sizes and colors). While the mouse moves over
// the cell, a bar shows the channel, its kind (stream) and the controls:
// Reload, and Sound where WonderWall has no sound button of its own for the
// cell (on the Mac it has: the one in the cell's corner).
(() => {
  'use strict';
  const query = new URLSearchParams(location.search);
  const src = query.get('src') || '';
  const name = query.get('name') || query.get('source') || ''; // default: the source's name in the catalog
  const video = document.getElementById('video');
  const status = document.getElementById('status');
  const state = document.getElementById('state');
  const bar = document.getElementById('bar');
  const reload = document.getElementById('reload');
  const sound = document.getElementById('sound');
  document.getElementById('name').textContent = name;
  document.getElementById('title').textContent = name;
  // WonderWall's own sound button decides what is heard in this cell.
  const wallSound = !!window.__wwSound;

  const kStill = 15000;    // playing, but no new picture for this long: load again
  const kMaxWait = 60000;  // the longest wait between tries
  const kBarSeconds = 3000; // the bar stays this long after the mouse stops
  let wait = 2000, retry = 0, pending = false, lastTime = -1, lastMoved = Date.now();
  let barTimer = 0, soundBlocked = false;

  function show(text, failed) {
    state.textContent = text;
    state.classList.toggle('ww-fail', !!failed);
    status.hidden = false;
  }

  function isHls(address) {
    return /\.m3u8($|[?#])/i.test(address);
  }

  // Why the browser gave up, in words for the people at the wall.
  function problem(error) {
    if (!error)
      return 'The stream stopped.';
    switch (error.code) {
    case 2: return 'The network failed: the stream cannot be reached.';
    case 3: return 'The stream cannot be decoded (its video or sound format).';
    case 4: return 'The stream is not there, or not in a format this browser plays.';
    default: return 'The stream stopped.';
    }
  }

  // The bar: shown while the mouse moves, and for as long as the browser
  // keeps the sound off (so the way to hear it is in sight).
  function showSound() {
    sound.hidden = wallSound;
    sound.textContent = video.muted ? 'Sound off' : 'Sound on';
    sound.classList.toggle('active', !video.muted);
  }
  function showBar() {
    showSound();
    bar.hidden = false;
    document.body.classList.remove('idle');
    clearTimeout(barTimer);
    barTimer = setTimeout(() => {
      if (soundBlocked)
        return;
      bar.hidden = true;
      document.body.classList.add('idle');
    }, kBarSeconds);
  }

  function start() {
    clearTimeout(retry);
    pending = false;
    lastTime = -1;
    lastMoved = Date.now();
    show('Connecting...');
    video.src = src;
    play();
  }

  // With sound if the browser allows it; else muted, with the bar up and
  // its Sound button to hear it (a click lets a page play sound).
  function play() {
    const attempt = video.play();
    if (!attempt)
      return;
    attempt.catch((error) => {
      if (error && error.name === 'NotAllowedError' && !video.muted) {
        video.muted = true;
        soundBlocked = !wallSound;
        if (soundBlocked)
          showBar();
        play();
      }
    });
  }

  function again(why, failed) {
    clearTimeout(retry);
    pending = true;
    show(why + ' Trying again in ' + Math.round(wait / 1000) + ' s.', failed);
    retry = setTimeout(start, wait);
    wait = Math.min(wait * 2, kMaxWait);
  }

  document.addEventListener('mousemove', showBar);
  document.addEventListener('mouseleave', () => {
    if (!soundBlocked) {
      bar.hidden = true;
      document.body.classList.add('idle');
    }
  });
  reload.addEventListener('click', () => {
    wait = 2000;
    start();
    showBar();
  });
  sound.addEventListener('click', () => {
    video.muted = !video.muted;
    soundBlocked = false;
    play();
    showBar();
  });
  video.addEventListener('volumechange', showSound);
  video.addEventListener('playing', () => {
    status.hidden = true;
    wait = 2000;
  });
  video.addEventListener('waiting', () => { if (!pending) show('Waiting for the stream...'); });
  video.addEventListener('timeupdate', () => {
    if (video.currentTime !== lastTime) {
      lastTime = video.currentTime;
      lastMoved = Date.now();
    }
  });
  video.addEventListener('error', () => again(problem(video.error), true));
  video.addEventListener('ended', () => again('The stream ended.', false));
  setInterval(() => { // a stream can stand still without saying so
    if (!video.paused && video.readyState > 0 && Date.now() - lastMoved > kStill && !pending)
      again('No new picture for ' + kStill / 1000 + ' s.', false);
  }, 1000);

  document.body.classList.add('idle');
  if (!src) {
    show('No stream: give the source src=<address> in Admin View (Edit sources).', true);
  } else if (isHls(src) && !video.canPlayType('application/vnd.apple.mpegurl')) {
    show('This browser does not play HLS streams (.m3u8). A newer version of the browser does.', true);
  } else {
    start();
  }
})();
