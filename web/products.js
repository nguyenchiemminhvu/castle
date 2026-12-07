(function () {
  // Add new products to this array; each entry renders as one card.
  const PRODUCTS = [
    {
      name: 'ubx_location_lib',
      category: 'GNSS location',
      summary: 'CASTLE-based location library dedicated to u-blox GNSS receivers.',
      platforms: ['Embedded Linux', 'Zephyr RTOS'],
      license: 'MIT',
      url: 'https://github.com/nguyenchiemminhvu/ubx_location_lib'
    }
  ];

  function element(tag, className, text) {
    const node = document.createElement(tag);
    if (className) node.className = className;
    if (text) node.textContent = text;
    return node;
  }

  function createCard(product) {
    const card = element('article', 'product-card');
    const heading = element('h2');
    const link = element('a', null, product.name + ' ');
    const arrow = element('span', null, '↗');
    const tags = element('ul', 'product-tags');

    link.href = product.url;
    link.target = '_blank';
    link.rel = 'noreferrer';
    arrow.setAttribute('aria-hidden', 'true');
    link.appendChild(arrow);
    heading.appendChild(link);

    card.appendChild(element('p', 'product-category', product.category));
    card.appendChild(heading);
    card.appendChild(element('p', 'product-summary', product.summary));

    product.platforms.concat([product.license]).forEach(function (label) {
      tags.appendChild(element('li', null, label));
    });
    card.appendChild(tags);

    return card;
  }

  const list = document.getElementById('product-list');
  if (!list) return;

  const fragment = document.createDocumentFragment();
  PRODUCTS.forEach(function (product) {
    fragment.appendChild(createCard(product));
  });
  list.appendChild(fragment);
})();
