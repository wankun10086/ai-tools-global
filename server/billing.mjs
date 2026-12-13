// Payments stay with the provider. Only an administrator can grant access.
export function validateBilling({price, instructions, checkout}) {
  const fields = [price, instructions, checkout];
  if (fields.some(v => typeof v !== 'string' || /[\p{Cc}\p{Cf}]/u.test(v))) return null;
  [price, instructions, checkout] = fields.map(v=>v.trim());
  if (price.length > 48 || instructions.length > 300 || checkout.length > 240) return null;
  if (checkout) {
    if (!price || !/^(?:https:\/\/buy\.stripe\.com\/[A-Za-z0-9_-]+|https:\/\/www\.paypal\.com\/ncp\/payment\/[A-Za-z0-9_-]+)\/?$/.test(checkout)) return null;
  }
  return {price, instructions, checkout};
}
