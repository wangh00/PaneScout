const root = document.documentElement;
const theme = document.querySelector("#theme");
const toggle = document.querySelector("#toggle");
const navigation = document.querySelector("nav");
const screenImage = document.querySelector("#screen");
const tabs = document.querySelectorAll("[data-shot]");
const descriptions = document.querySelectorAll(".descriptions p");
const dialog = document.querySelector("dialog");
const search = document.querySelector("input");
const examples = document.querySelectorAll(".examples button");
const results = document.querySelector(".sample ul");
const motion = matchMedia("(prefers-reduced-motion: reduce)");

const mirror = document.querySelector("#mirror");
const downloadStatus = document.querySelectorAll("#download-status span");
function showDownloadStatus(state) {
  for (const message of downloadStatus) message.hidden = message.dataset.state !== state;
}
mirror.hidden = false;
mirror.onclick = async () => {
  mirror.disabled = true;
  showDownloadStatus("loading");
  try {
    const response = await fetch(mirror.dataset.url, {
      referrerPolicy: "no-referrer",
      signal: AbortSignal.timeout(60000),
    });
    if (!response.ok) {
      showDownloadStatus("unavailable");
      return;
    }
    const file = await response.blob();
    const digest = await crypto.subtle.digest("SHA-256", await file.arrayBuffer());
    const hash = Array.from(new Uint8Array(digest), byte => byte.toString(16).padStart(2, "0")).join("");
    if (hash !== mirror.dataset.sha256) {
      showDownloadStatus("mismatch");
      return;
    }
    const link = document.createElement("a");
    link.href = URL.createObjectURL(file);
    link.download = mirror.dataset.name;
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 30000);
    showDownloadStatus("verified");
  } catch {
    showDownloadStatus("unavailable");
  } finally {
    mirror.disabled = false;
  }
};

function setDark(dark) {
  root.classList.toggle("dark", dark);
  theme.querySelector("use").setAttribute("href", dark ? "#sun" : "#moon");
}
const savedTheme = localStorage.getItem("wclar.theme") ?? localStorage.getItem("panescout.theme");
setDark(savedTheme ? savedTheme === "dark" : matchMedia("(prefers-color-scheme: dark)").matches);
theme.onclick = () => {
  const dark = !root.classList.contains("dark");
  setDark(dark);
  localStorage.setItem("wclar.theme", dark ? "dark" : "light");
};

function openMenu(open) {
  navigation.classList.toggle("open", open);
  toggle.setAttribute("aria-expanded", String(open));
  toggle.querySelector("use").setAttribute("href", open ? "#close" : "#menu");
}
toggle.onclick = () => openMenu(!navigation.classList.contains("open"));
document.addEventListener("click", event => {
  if (!toggle.contains(event.target) && navigation.classList.contains("open")) openMenu(false);
});
document.addEventListener("keydown", event => {
  if (event.key === "Escape" && navigation.classList.contains("open")) {
    openMenu(false);
    toggle.focus();
  }
});

const screenshotVersion = new URL(screenImage.src).search;
function screenshot(view) {
  return view + (root.lang === "en" ? "-en" : "") + ".png" + screenshotVersion;
}

tabs.forEach((tab, index) => {
  tab.onclick = () => {
    if (tab.getAttribute("aria-pressed") === "true") return;
    tabs.forEach((item, i) => {
      item.setAttribute("aria-pressed", String(index === i));
      descriptions[i].hidden = index !== i;
    });
    screenImage.src = screenshot(tab.dataset.shot);
    screenImage.alt = tab.textContent;
  };
});
screenImage.onload = () => {
  if (!motion.matches) screenImage.animate([{ opacity: .6 }, { opacity: 1 }], { duration: 240 });
};
document.querySelector(".frame").onclick = () => {
  const image = dialog.querySelector("img");
  image.src = screenImage.src;
  image.alt = screenImage.alt;
  dialog.showModal();
  dialog.querySelector("div").scrollTo(0, 0);
};
dialog.onclick = event => {
  if (event.target === dialog || event.target.closest("button")) dialog.close();
};

const files = [
  { zh: "项目合同.pdf", initials: "xmht", pinyin: "xiangmuhetong", en: "Launch plan.pdf", folder: "Studio", day: "today", tag: "blue" },
  { zh: "项目合同草稿.docx", initials: "xmhtcg", pinyin: "xiangmuhetongcaogao", en: "Launch plan draft.docx", folder: "Studio", day: "yesterday", tag: "orange" },
  { zh: "品牌手册.pdf", initials: "ppsc", pinyin: "pinpaishouce", en: "Brand guide.pdf", folder: "Delivery", day: "today", tag: "green" },
  { zh: "年度预算.xlsx", initials: "ndys", pinyin: "nianduyusuan", en: "Annual budget.xlsx", folder: "Delivery", day: "yesterday", tag: "blue" },
];

const tagNames = { blue: "蓝色", orange: "橙色", green: "绿色" };
const dayNames = { today: "今天", yesterday: "昨天" };

function filterFiles() {
  const english = root.lang === "en";
  const terms = search.value.trim().toLowerCase().split(/\s+/);
  results.replaceChildren();
  for (const file of files) {
    const name = english ? file.en : file.zh;
    const extension = name.split(".").pop();
    const matches = terms.every(term => {
      if (term.startsWith("ext:")) return term.slice(4).split(",").includes(extension);
      if (term.startsWith("tag:")) return [file.tag, tagNames[file.tag]].includes(term.slice(4));
      if (term.startsWith("path:")) return file.folder.toLowerCase().includes(term.slice(5));
      if (term.startsWith("dm:")) return term.slice(3) === file.day;
      const exclude = term.startsWith("!");
      const keyword = exclude ? term.slice(1) : term;
      const found = name.toLowerCase().includes(keyword) ||
        (!english && (file.initials.includes(keyword) || file.pinyin.includes(keyword)));
      return exclude ? !found : found;
    });
    if (!matches) continue;
    const row = document.createElement("li");
    row.dataset.type = extension.toUpperCase();
    row.dataset.tag = file.tag;
    const label = document.createElement("span");
    label.textContent = name;
    const detail = document.createElement("small");
    const day = english ? file.day : dayNames[file.day];
    const tag = english ? file.tag : tagNames[file.tag];
    detail.textContent = [file.folder, day, tag].join(" · ");
    label.append(detail);
    row.append(label);
    results.append(row);
  }
  if (!results.childElementCount) {
    const row = document.createElement("li");
    row.textContent = english ? "No matching sample files" : "没有匹配的示例文件";
    results.append(row);
  }
}
let typing;
search.oninput = () => {
  clearInterval(typing);
  filterFiles();
};
examples.forEach(button => {
  button.onclick = () => {
    clearInterval(typing);
    const query = button.textContent;
    search.value = "";
    if (motion.matches) {
      search.value = query;
      filterFiles();
      return;
    }
    typing = setInterval(() => {
      search.value = query.slice(0, search.value.length + 1);
      filterFiles();
      if (search.value === query) clearInterval(typing);
    }, 85);
  };
});

function setLanguage(english) {
  root.lang = english ? "en" : "zh-CN";
  for (const node of document.querySelectorAll("[data-en]")) {
    node.dataset.zh ??= node.textContent;
    node.textContent = english ? node.dataset.en : node.dataset.zh;
  }
  for (const node of document.querySelectorAll("[data-label]")) {
    node.dataset.zhLabel ??= node.getAttribute("aria-label");
    node.setAttribute("aria-label", english ? node.dataset.label : node.dataset.zhLabel);
  }
  const active = document.querySelector('[data-shot][aria-pressed="true"]');
  screenImage.src = screenshot(active.dataset.shot);
  screenImage.alt = active.textContent;
  for (const image of document.querySelectorAll("img[data-view]")) {
    image.src = screenshot(image.dataset.view);
    image.dataset.zhAlt ??= image.alt;
    image.alt = english ? image.dataset.alt : image.dataset.zhAlt;
  }
  search.placeholder = search.getAttribute("aria-label");
  clearInterval(typing);
  search.value = "";
  filterFiles();
}
const language = localStorage.getItem("wclar.lang") ?? localStorage.getItem("panescout.lang") ?? navigator.language;
setLanguage(!language.toLowerCase().startsWith("zh"));
document.querySelector("#language").onclick = () => {
  setLanguage(root.lang !== "en");
  localStorage.setItem("wclar.lang", root.lang);
};
