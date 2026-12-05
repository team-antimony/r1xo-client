const PROTON_URL = "https://drive.proton.me/urls/7EWP7T0VYW#Z5umHh1ibdYC";
const SITE_HOST = "r1xo.imaginary.network";

export async function onRequestGet() {
  return new Response("POST the download form.", {
    status: 405,
    headers: { Allow: "POST", "Cache-Control": "no-store" },
  });
}

export async function onRequestPost({ request, env }) {
  if (!env.TURNSTILE_SECRET) {
    return new Response("Download gate is not configured.", {
      status: 503,
      headers: { "Cache-Control": "no-store" },
    });
  }

  let token = "";
  try {
    const form = await request.formData();
    token = form.get("cf-turnstile-response") || "";
  } catch {
    return new Response("Bad form submission.", {
      status: 400,
      headers: { "Cache-Control": "no-store" },
    });
  }
  if (!token) {
    return new Response("Complete the Turnstile check first.", {
      status: 400,
      headers: { "Cache-Control": "no-store" },
    });
  }

  const body = new URLSearchParams({
    secret: env.TURNSTILE_SECRET,
    response: token,
    remoteip: request.headers.get("CF-Connecting-IP") || "",
  });
  const verified = await fetch(
    "https://challenges.cloudflare.com/turnstile/v0/siteverify",
    { method: "POST", body }
  );
  const result = await verified.json();
  if (
    !result.success ||
    (result.hostname && result.hostname !== SITE_HOST) ||
    (result.action && result.action !== "server-download")
  ) {
    return new Response("Turnstile check failed. Try again.", {
      status: 403,
      headers: { "Cache-Control": "no-store" },
    });
  }

  return new Response(null, {
    status: 303,
    headers: {
      Location: PROTON_URL,
      "Cache-Control": "no-store",
      "Referrer-Policy": "no-referrer",
    },
  });
}
